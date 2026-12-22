#!/usr/bin/env python3
"""The swamp plant set: the water plants, palms and trees of an Okavango-type swamp (docs/23-swamp-foliage.md).

    python3 swamp.py atlas [--sheet] [--only grass,reeds,leaf,palm]   drawn and scanned sprites -> the atlases
    python3 swamp.py bake [names ...]                                 tufts, fronds and sprays -> cards (Blender, Cycles)
    python3 swamp.py shots [names ...] [--sheet NAME]                 look-dev pictures (Blender, Cycles)
    python3 swamp.py export [names ...]                               game models, textures, materials -> sandbox/assets

A third plant set of the jungle's tools, made out of the savanna's (``../savanna``): its painter, its scans, its
tuft and spray builders, its tree and bush builders, its grass tufts and its exporter, pointed at a set called
``swamp`` (``models/swamp``, ``textures/swamp``, ``materials/swamp``). What is the swamp's own is in this file:

- **Drawn sprites**: the papyrus mop, the reed's plume, the bulrush's velvet spike, a lily pad and its flowers,
  the fan palm's leaf.
- **Baked cards** (``SUBJECTS``): a clump of papyrus, of reed, of bulrush, of swamp grass, of sedge and of hippo
  grass from the side; a raft of lily pads from above; the wild date palm's frond; sprays of dark evergreen leaves.
- **Grasses** (``GRASSES``): each of those clumps as a ``GrassLayer`` tuft (cards near by, plain blades far off),
  and the water lily, whose "tuft" is pads lying ``LILY_DEPTH`` above its root, at the water line of the shelf
  the scene gives it.
- **Species**: wild date palm, real fan palm and its young thicket, jackalberry, water berry, water fig and a
  drowned tree.

Everything made lands in ``.cache/`` (git-ignored). Run ``atlas`` once before the first ``bake`` (the single
sprites must exist to build a tuft from), and again after it.
"""
import importlib.util
import json
import math
import os
import random
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SAVANNA = os.path.abspath(os.path.join(HERE, "..", "savanna"))
sys.path.insert(0, SAVANNA)

import atlas as savanna_atlas  # noqa: E402  (the painter and the savanna's scans; puts the jungle tools on the path)
import flora  # noqa: E402  (the savanna's barks, tree and bush builders)
import grasses  # noqa: E402  (grass tufts as game meshes)
import sprays  # noqa: E402  (tuft and spray builders)
import scans  # noqa: E402  (game trees out of scanned ones)
import plants as pl  # noqa: E402
from plants import UP, arc, blade, heading, norm, rot, species, tube  # noqa: E402

lv = savanna_atlas.lv
Paint, _vary, _mix = savanna_atlas.Paint, savanna_atlas._vary, savanna_atlas._mix
Y = np.array([0.0, 1.0, 0.0])
TAU = 2 * math.pi


# ------------------------------------------------------------------------------------------ drawn sprites

#: the culm sprite's own colour: everything built from it (culms, rays, threads) is tinted from this
CULM = (0.27, 0.36, 0.17)


def draw_papyrus_culm(seed=1, w=20, h=256, colour=CULM):
    """A papyrus culm to wrap round a thin tube: smooth green with no joints, a little paler along its edges."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    p.poly([(0, 0), (w, 0), (w, h), (0, h)], colour, 0.5)
    for x in (w * 0.2, w * 0.55, w * 0.85):
        p.line([(x, 0), (x + rng.uniform(-1, 1), h)], 2.0, _vary(rng, _mix(colour, (0.4, 0.46, 0.24), 0.5), 0.06), 0.7)
    colour_a, alpha, normal, orm = p.result(rough=0.4, bump=0.4, grain=0.06, seed=seed)
    return colour_a, np.ones_like(alpha), normal, orm


def draw_reed_plume(seed=1, w=130, h=400):
    """A reed's plume: a nodding, one-sided feather of fine drooping branches, purple-brown going silver."""
    rng = np.random.default_rng(seed)
    base = (0.5, 0.4, 0.36)
    p = Paint(w, h, ground=base)
    spine, x, y, t = [], w * 0.42, 0.0, math.pi / 2
    for s in range(24):
        spine.append((x, y))
        t -= 0.02 + 0.03 * (s / 24) ** 2
        x, y = x + math.cos(t) * h * 0.96 / 24, y + math.sin(t) * h * 0.96 / 24
    p.line(spine, 1.6, (0.56, 0.5, 0.3), 0.6)
    for k in range(70):
        f = rng.uniform(0.2, 0.98)
        at = spine[int(f * 23)]
        side = 1 if rng.random() < 0.72 else -1
        a = math.pi / 2 - side * rng.uniform(0.35, 0.8)
        length = h * 0.26 * (1.0 - 0.6 * f) * rng.uniform(0.6, 1.0)
        pts, bx, by = [at], at[0], at[1]
        for s in range(5):
            a -= side * 0.22
            bx, by = bx + math.cos(a) * length / 5, by + math.sin(a) * length / 5
            pts.append((bx, by))
        c = _vary(rng, _mix(base, (0.78, 0.74, 0.68), rng.uniform(0.0, 0.7)), 0.12)
        p.line(pts, 0.8, c, 0.7)
        for q in pts[1:]:
            p.oval((q[0] + rng.uniform(-2, 2), q[1] + rng.uniform(-2, 2)), 7, 2.4, a, _vary(rng, c, 0.1), 0.9)
    return p.result(rough=0.6, bump=0.7, seed=seed)


def draw_typha_head(seed=1, w=44, h=330):
    """A bulrush's spike on the top of its stem: a brown velvet cylinder, and the thin tan spike above it."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.34, 0.22, 0.12))
    p.line([(w / 2, 0), (w / 2, h * 0.97)], 3.2, (0.42, 0.5, 0.24), 0.5)
    lo, hi = h * 0.38, h * 0.76
    p.line([(w / 2, lo), (w / 2, hi)], 21, (0.3, 0.18, 0.09), 1.0)
    p.oval((w / 2, lo), 21, 16, 0.0, (0.3, 0.18, 0.09), 1.0)
    p.oval((w / 2, hi), 21, 16, 0.0, (0.3, 0.18, 0.09), 1.0)
    for k in range(60):
        y = rng.uniform(lo, hi)
        p.oval((w / 2 + rng.uniform(-8, 8), y), 5, 2.2, math.pi / 2, _vary(rng, (0.36, 0.23, 0.12), 0.2), 1.0)
    p.line([(w / 2, hi + 12), (w / 2, h * 0.97)], 7, (0.6, 0.5, 0.3), 0.8)
    return p.result(rough=0.7, bump=0.5, seed=seed)


def draw_lily_pad(seed=1, w=384, h=384, colour=(0.11, 0.175, 0.07), young=0.0):
    """A water lily's leaf from above: a round waxy pad split to its middle (the split at the bottom of the
    sprite), veins forking out to a wavy rim that is going red-brown, blotched, spotted and bitten.
    young: 0..1, how far it still has the maroon of a new leaf."""
    from PIL import Image, ImageDraw, ImageFilter
    rng = np.random.default_rng(seed)
    noise, normal_of = savanna_atlas._noise, savanna_atlas._normal_from_height
    yy, xx = np.mgrid[0:h, 0:w]
    u, v = (xx + 0.5) / w * 2 - 1, 1 - (yy + 0.5) / h * 2
    r, th = np.hypot(u, v), np.arctan2(v, u)
    off = np.abs(((th + math.pi / 2 + math.pi) % TAU) - math.pi)        # angle from the split
    rim = 0.93 * (1 + 0.022 * np.sin(th * 7 + seed) + 0.014 * np.sin(th * 13 + 2.3 * seed) + 0.008 * np.sin(th * 29 + seed))
    split = math.radians(rng.uniform(3.5, 8))
    open_ = split + 0.3 * np.clip((r - 0.72 * rim) / (0.28 * rim), 0, 1) ** 2.5     # the lobes' corners are rounded
    alpha = np.clip((rim - r) * w / 2, 0, 1) * np.clip((off - open_) * np.maximum(r, 0.02) * w / 2, 0, 1)
    for k in range(rng.integers(0, 3)):       # bites out of the rim
        a, size = rng.uniform(-math.pi / 2 + 0.6, 1.5 * math.pi - 0.6), rng.uniform(0.04, 0.1)
        alpha *= np.clip((np.hypot(u - math.cos(a) * 0.95, v - math.sin(a) * 0.95) - size) * w / 2, 0, 1)

    ss = 3      # the veins: from the middle, forking twice on their way to the rim
    veins = Image.new("L", (w * ss, h * ss), 0)
    d = ImageDraw.Draw(veins)

    def px(a, dist):
        return ((1 + math.cos(a) * dist) * w * ss / 2, (1 - math.sin(a) * dist) * h * ss / 2)

    count = int(rng.integers(15, 20))
    for k in range(count):
        a = -math.pi / 2 + split + (TAU - 2 * split) * (k + 0.5 + rng.uniform(-0.2, 0.2)) / count
        d.line([px(a, 0.0), px(a, 0.5)], fill=255, width=ss * 2)
        for a1 in (a - 0.09, a + 0.09):
            d.line([px(a, 0.5), px(a1, 0.74)], fill=220, width=round(ss * 1.5))
            for a2 in (a1 - 0.045, a1 + 0.045):
                d.line([px(a1, 0.74), px(a2, 0.91)], fill=170, width=ss)
    vein = np.asarray(veins.filter(ImageFilter.GaussianBlur(ss * 0.7)).resize((w, h), Image.BOX), dtype=np.float32) / 255.0

    low, mid, fine = noise((h, w), (5, 5), rng), noise((h, w), (22, 22), rng), noise((h, w), (h // 3, w // 3), rng)
    base = np.array(colour, dtype=np.float32)
    col = base * (0.72 + 0.5 * low[..., None]) * (0.9 + 0.2 * mid[..., None]) * (0.94 + 0.12 * fine[..., None])
    col = col + (np.array(_mix(colour, (0.3, 0.36, 0.12), 0.8)) - col) * (vein * 0.6)[..., None]
    edge = np.clip((r - 0.83 * rim) / (0.17 * rim), 0, 1) ** 2 * (0.5 + 0.5 * mid)
    col = col + (np.array([0.24, 0.13, 0.07]) - col) * (edge * 0.75)[..., None]
    col = col + (np.array([0.25, 0.12, 0.1]) * (0.8 + 0.4 * low[..., None]) - col) * young
    rough = 0.2 + 0.16 * mid + 0.1 * edge
    height = 0.5 - 0.28 * vein + 0.1 * (mid - 0.5) + 0.2 * np.clip((r - 0.8 * rim) / (0.2 * rim), 0, 1) ** 2
    for k in range(rng.integers(0, 4) if young < 0.3 else 0):       # dead spots with a yellow ring
        a, dist, size = rng.uniform(0, TAU), rng.uniform(0.25, 0.85), rng.uniform(0.02, 0.07)
        q = np.hypot(u - math.cos(a) * dist, (v - math.sin(a) * dist) * rng.uniform(0.7, 1.4)) / size
        spot, ring = np.clip(1.3 - q, 0, 1) ** 0.6, np.clip(1 - np.abs(q - 1.25) / 0.6, 0, 1)
        col = col + (np.array([0.36, 0.36, 0.12]) - col) * (ring * 0.3)[..., None]
        col = col + (np.array([0.27, 0.17, 0.07]) - col) * (spot * 0.9)[..., None]
        rough = rough + 0.4 * spot
        height = height - 0.1 * spot
    normal = normal_of((height * 4.0).astype(np.float32), 0.7)
    orm = np.dstack([np.ones_like(low), np.clip(rough, 0.05, 1), np.zeros_like(low)]).astype(np.float32)
    return np.clip(col, 0, 1).astype(np.float32), alpha.astype(np.float32), normal, orm


def draw_lily_petal(seed=1, w=48, h=176):
    """One petal of a water lily, white (its colour comes from the mesh): a narrow pointed oval, creased down
    its middle, a little green at its foot."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=(0.93, 0.93, 0.9))
    out = []
    for k in range(25):
        t = k / 24
        out.append((t, 0.46 * w * math.sin(math.pi * t ** 0.8) ** 0.75 * (1.0 - 0.25 * t)))
    p.poly([(w / 2 - x, t * h) for t, x in out] + [(w / 2 + x, t * h) for t, x in reversed(out)], (0.93, 0.93, 0.9), 0.45)
    for k in range(7):      # faint veins along it
        x = w / 2 + (k - 3) * w * 0.1
        p.line([(x, h * 0.05), (w / 2 + (x - w / 2) * 0.5, h * 0.9)], 1.0, _vary(rng, (0.86, 0.87, 0.84), 0.02), 0.5)
    p.line([(w / 2, 0), (w / 2, h * 0.93)], 1.6, (0.84, 0.85, 0.8), 0.25)
    p.poly([(w / 2 - 5, 0), (w / 2 + 5, 0), (w / 2, h * 0.12)], (0.74, 0.8, 0.55), 0.4)
    return p.result(rough=0.45, bump=0.5, grain=0.03, seed=seed)


def draw_fan_strip(seed=1, w=96, h=768, colour=(0.36, 0.42, 0.3)):
    """One flank of a fan palm leaf's pleat, from the leaf's middle (bottom) to a segment's tip (top): a plain
    strip of close parallel veins, paler and yellower where the segments join at the stalk, a thread of fibre
    along the fold, the tip dry. It has no outline of its own: the leaf's geometry gives it one."""
    rng = np.random.default_rng(seed)
    p = Paint(w, h, ground=colour)
    for band in range(24):
        y0, y1 = h * band / 24, h * (band + 1) / 24 + 1
        f = band / 23
        c = _mix(colour, (0.55, 0.56, 0.36), max(0.0, 0.5 - f * 2.2))            # pale by the stalk
        c = _mix(c, (0.56, 0.5, 0.33), max(0.0, (f - 0.82) / 0.18) ** 2)          # dry at the tip
        p.poly([(0, y0), (w, y0), (w, y1), (0, y1)], c, 0.5)
    for k in range(26):
        x = w * (k + 0.5) / 26 + rng.uniform(-0.8, 0.8)
        shade = rng.uniform(-0.1, 0.1)
        c = _mix(colour, (0.5, 0.56, 0.38) if shade > 0 else (0.22, 0.28, 0.2), abs(shade) * 4)
        p.line([(x, 0), (x + rng.uniform(-1.5, 1.5), h)], rng.uniform(0.6, 1.3), c, 0.5 + shade * 2)
    p.line([(1.5, 0), (1.5, h)], 2.2, (0.6, 0.6, 0.42), 0.85)        # the fold's rib
    for k in range(rng.integers(2, 6)):                              # blemishes
        y = rng.uniform(0.2, 1.0) * h
        p.oval((rng.uniform(0.1, 0.9) * w, y), rng.uniform(10, 40), rng.uniform(3, 8), math.pi / 2, _vary(rng, (0.5, 0.42, 0.26), 0.15), 0.4)
    colour_a, alpha, normal, orm = p.result(rough=0.5, bump=0.8, grain=0.08, seed=seed)
    return colour_a, np.ones_like(alpha), normal, orm


# ------------------------------------------------------------------------------------------------ the set

_SAVANNA_SPRITES = {sp["name"]: sp for spec in lv.ATLASES.values() for sp in spec["sprites"]}

lv.SET = "swamp"
lv.DEFAULT_OUT = os.path.join(HERE, ".cache", "textures")
lv.BAKES = os.path.join(HERE, ".cache", "bakes")
pl._sprites = None

lv.PROCEDURAL = dict(lv.PROCEDURAL)
lv.PROCEDURAL.update({
    "leaflet": lambda: lv.draw_leaflet(1),
    "stalk": lambda: lv.draw_stalk(1),
    "papyrus_culm": lambda: draw_papyrus_culm(1),
    "reed_plume_a": lambda: draw_reed_plume(1),
    "reed_plume_b": lambda: draw_reed_plume(2),
    "typha_head": lambda: draw_typha_head(1),
    "lily_pad_a": lambda: draw_lily_pad(1),
    "lily_pad_b": lambda: draw_lily_pad(2, colour=(0.13, 0.185, 0.065)),
    "lily_pad_c": lambda: draw_lily_pad(3, colour=(0.14, 0.17, 0.07)),
    "lily_pad_young": lambda: draw_lily_pad(4, colour=(0.14, 0.17, 0.07), young=0.55),
    "lily_petal": lambda: draw_lily_petal(1),
    "fan_strip_a": lambda: draw_fan_strip(1),
    "fan_strip_b": lambda: draw_fan_strip(2, colour=(0.38, 0.43, 0.29)),
})


def drawn(name, cell):
    return lv.sprite(name, "proc:" + name, None, cell=cell, whole=True)


def baked(name, area):
    """A card baked by ``bake``: ``area`` pixels of the atlas, in the shape of the baked picture."""
    path = os.path.join(lv.BAKES, name + "_albedo.png")
    cell = (int(math.sqrt(area)), int(math.sqrt(area)))
    if os.path.exists(path):
        from PIL import Image
        w, h = Image.open(path).size
        cell = (int(round(math.sqrt(area * w / h) / 2) * 2), int(round(math.sqrt(area * h / w) / 2) * 2))
    return lv.sprite(name, "bake:" + name, None, cell=cell, whole=True)


def _savanna(*names):
    return [_SAVANNA_SPRITES[n] for n in names]


lv.ATLASES = {
    # single sprites the tufts are built from, the short tufts and the lilies
    "grass": dict(size=2048, sprites=[
        *_savanna("blade_a", "blade_b", "blade_c", "blade_d", "blade_e", "blade_f", "blade_g", "blade_h", "culm", "bristle", "cat_tail"),
        drawn("reed_plume_a", (130, 400)), drawn("reed_plume_b", (130, 400)), drawn("typha_head", (44, 330)),
        drawn("lily_pad_a", (384, 384)), drawn("lily_pad_b", (384, 384)), drawn("lily_pad_c", (384, 384)), drawn("lily_pad_young", (384, 384)),
        drawn("lily_petal", (48, 176)),
        baked("tuft_sedge_a", 200000), baked("tuft_sedge_b", 200000), baked("tuft_hippo_a", 230000), baked("tuft_hippo_b", 230000),
        baked("lily_top_a", 260000), baked("lily_top_b", 260000),
    ]),
    # papyrus: its culm, its heads photographed from modelled ones, and whole clumps for far off
    "papyrus": dict(size=2048, sprites=[
        drawn("papyrus_culm", (20, 256)),
        baked("wedge_a", 330000), baked("wedge_b", 330000), baked("wedge_c", 330000), baked("wedge_young", 200000), baked("wedge_old", 330000),
        baked("tuft_papyrus_a", 520000), baked("tuft_papyrus_b", 520000),
    ]),
    # the other tall clumps of the perennial swamp
    "reeds": dict(size=2048, sprites=[
        baked("tuft_reed_a", 400000), baked("tuft_reed_b", 400000),
        baked("tuft_bulrush_a", 270000), baked("tuft_bulrush_b", 270000), baked("tuft_miscanthus_a", 270000), baked("tuft_miscanthus_b", 270000),
    ]),
    # the trees' leaves and the sprays baked from them; bare twigs for the drowned tree
    "leaf": dict(size=2048, sprites=[
        *_savanna("oval_a", "oval_b", "oval_c", "oval_d", "twig_a", "twig_b", "twig_c"),
        baked("spray_jackal_a", 300000), baked("spray_jackal_b", 300000), baked("spray_berry_a", 300000), baked("spray_berry_b", 300000),
    ]),
    # branch units photographed from the scanned trees (scans.py)
    "crown": dict(size=2048, sprites=[baked(c["name"], c["width"] * c["length"] * scans.PPM ** 2 * (0.22 if c["length"] > 0.9 else 0.6))
                                      for c in scans.cards()]),
    "palm": dict(size=2048, sprites=[
        drawn("leaflet", (96, 1024)), drawn("stalk", (48, 512)), drawn("fan_strip_a", (96, 768)), drawn("fan_strip_b", (96, 768)),
        baked("fan_a", 520000), baked("fan_b", 520000),
        baked("frond_date_a", 440000), baked("frond_date_b", 440000),
    ]),
}

pl.BARKS.update({
    "bark_fanpalm": ("palm_tree_bark", (0.37, 0.35, 0.33)),     # the fan palm's grey, ringed trunk
    "bark_date": ("palm_tree_bark", (0.36, 0.3, 0.25)),        # the wild date palm's, darker and rough with leaf bases
    "bark_dark": ("bark_brown_01", (0.42, 0.4, 0.38)),         # jackalberry: near black, in small square plates
    "bark_drowned": ("bark_willow_02", (0.8, 0.8, 0.8)),       # a tree dead in the water, weathered grey
})
pl.TRANSLUCENCY.update({"grass": 0.5, "reeds": 0.5, "papyrus": 0.5, "leaf": 0.3, "palm": 0.35, "crown": 0.35})
pl.TRANSMIT_GAIN.update({"grass": 1.6, "reeds": 1.6, "papyrus": 1.6, "leaf": 1.7, "palm": 1.7, "crown": 1.8})

#: scanned wood: group -> (model, the map names' prefix, resolution, bleached). A bleached bark is the same
#: photograph with its colour taken out: wood that has stood dead in the sun and the water.
SCAN_WOOD = {
    "scan_bark_a": ("island_tree_01", "", "4k", False),
    "scan_bark_b": ("island_tree_02", "", "4k", False),
    "scan_twig": ("island_tree_01", "branches_", "2k", False),
    "scan_bone_a": ("island_tree_01", "", "4k", True),
    "scan_bone_b": ("island_tree_02", "", "4k", True),
    "scan_bone_twig": ("island_tree_01", "branches_", "2k", True),
}


#: what a scanned wood group's albedo is multiplied by (the scans are of a pale coastal tree)
SCAN_TINT = {"scan_bark_a": (0.5, 0.47, 0.44), "scan_bark_b": (0.62, 0.58, 0.54), "scan_twig": (0.55, 0.5, 0.46)}


def scan_maps(group):
    """(albedo, normal, arm) image paths of a scanned wood group; a bleached albedo is made on first use."""
    model, prefix, res, bleached = SCAN_WOOD[group]
    folder = os.path.join(scans.MODELS, model, "textures")
    albedo = os.path.join(folder, f"{model}_{prefix}diff_{res}.jpg")
    if bleached:
        out = os.path.join(scans.CACHE, f"{group}_albedo.jpg")
        if not os.path.exists(out):
            from PIL import Image
            Image.MAX_IMAGE_PIXELS = None
            im = np.asarray(Image.open(albedo).convert("RGB"), dtype=np.float32) / 255.0
            lum = im @ np.array([0.3, 0.55, 0.15], dtype=np.float32)
            grey = lum[..., None] * np.array([1.0, 0.985, 0.95], dtype=np.float32)
            im = np.clip((grey * 0.86 + im * 0.14) * 1.2 + 0.03, 0.0, 1.0)
            os.makedirs(scans.CACHE, exist_ok=True)
            Image.fromarray((im * 255).astype(np.uint8)).save(out, quality=90)
        albedo = out
    return albedo, os.path.join(folder, f"{model}_{prefix}nor_gl_{res}.jpg"), os.path.join(folder, f"{model}_{prefix}arm_{res}.jpg")


_plain_material_for = pl.material_for


def material_for(group):
    """The look-dev material of a mesh group: the jungle's, and scanned wood with its own photographs."""
    if not group.startswith("scan_") and group != grasses.FAR:
        return _plain_material_for(group)
    if group in pl._materials:
        try:
            pl._materials[group].name
            return pl._materials[group]
        except ReferenceError:
            pass
    import common as hs
    if group == grasses.FAR:        # the far shapes: no texture, their vertex colour alone
        mat, g = hs.new_material("swamp_far")
        bsdf = g.node("ShaderNodeBsdfPrincipled")
        vcol = g.node("ShaderNodeVertexColor")
        vcol.layer_name = "Col"
        g.link(vcol.outputs["Color"], bsdf.inputs["Base Color"])
        bsdf.inputs["Roughness"].default_value = 1.0
        g.link(bsdf.outputs["BSDF"], g.node("ShaderNodeOutputMaterial").inputs["Surface"])
        pl._materials[group] = mat
        return mat
    albedo, normal, arm = scan_maps(group)
    mat, g = hs.new_material(f"swamp_{group}")
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    out = g.node("ShaderNodeOutputMaterial")

    def tex(path, space):
        node = g.node("ShaderNodeTexImage")
        node.image = hs.load_image(path, space)
        return node

    a, n, o = tex(albedo, "sRGB"), tex(normal, "Non-Color"), tex(arm, "Non-Color")
    sep = g.node("ShaderNodeSeparateColor")
    g.link(o.outputs["Color"], sep.inputs["Color"])
    occl = g.node("ShaderNodeMath")
    occl.operation = "MULTIPLY_ADD"
    g.link(sep.outputs["Red"], occl.inputs[0])
    occl.inputs[1].default_value = 0.6
    occl.inputs[2].default_value = 0.4
    base = g.mix(1.0, a.outputs["Color"], occl.outputs["Value"], "RGBA", blend="MULTIPLY")
    g.link(g.mix(1.0, base, tuple(SCAN_TINT.get(group, (1.0, 1.0, 1.0))) + (1.0,), "RGBA", blend="MULTIPLY"), bsdf.inputs["Base Color"])
    g.link(sep.outputs["Green"], bsdf.inputs["Roughness"])
    nmap = g.node("ShaderNodeNormalMap")
    g.link(n.outputs["Color"], nmap.inputs["Color"])
    g.link(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    g.link(bsdf.outputs["BSDF"], out.inputs["Surface"])
    pl._materials[group] = mat
    return mat


pl.material_for = material_for


# ------------------------------------------------------------------------------------------- baked cards

GREEN_STEM = (0.55, 0.72, 0.42)


def _faces_camera(direction, rnd, turn=1.0):
    n = UP - direction * float(np.dot(UP, direction))
    return rot(norm(n), direction, rnd.uniform(-turn, turn))


PAPYRUS = "leaf_papyrus"            # the papyrus atlas's material group
RAY = (0.31, 0.4, 0.18)             # a head's rays
RAY_TIP = (0.42, 0.46, 0.24)       # the threads at their ends
SPIKELET = (0.46, 0.33, 0.17)       # the brown flowers among the threads
HEAD_OLD = (0.56, 0.45, 0.24)       # a head past its best
CULM_OLD = (0.4, 0.4, 0.19)         # a yellowing culm
STRAW = (0.63, 0.53, 0.33)          # a dead one
SHEATH = (0.42, 0.27, 0.16)         # the papery sheaths round a culm's foot


def _tone(target, shade=1.0):
    """The vertex colour that turns the culm sprite's green into ``target``."""
    return tuple(shade * t / c for t, c in zip(target, CULM))


def _ray(m, rnd, hub, d, length, bend, down, age, colour, thick, group):
    """One ray of a papyrus head: a thin stalk out of the hub along ``d``, bending ``bend`` towards ``down``, a few
    threads off its end and (on a grown head) brown spikelets among them."""
    pts, tip = arc(hub, d, length, bend, 6, toward=down)
    c = _vary(rnd_np(rnd), colour, 0.1)
    r = 0.0013 * thick
    tube(m, pts, [r, r, r * 0.9, r * 0.8, r * 0.7, r * 0.6, r * 0.5], group, sides=3, sprite="papyrus_culm", col=_tone(c, rnd.uniform(0.85, 1.05)))
    for j in range(rnd.randint(3, 5)):          # the threads
        td = norm(tip + np.array([rnd.uniform(-0.7, 0.7), rnd.uniform(-0.7, 0.7), rnd.uniform(-0.7, 0.7)]))
        tp, _ = arc(pts[-1], td, length * rnd.uniform(0.22, 0.4), 0.3 + age, 3, toward=down)
        tc = _mix(RAY_TIP, colour, 0.3) if age < 0.75 else _mix(HEAD_OLD, STRAW, 0.4)
        tube(m, tp, [r * 0.55, r * 0.5, r * 0.4, r * 0.3], group, sides=3, sprite="papyrus_culm", col=_tone(tc, rnd.uniform(0.85, 1.1)))
    if age >= 0.25:                             # the spikelets
        for j in range(rnd.randint(2, 4)):
            sd = norm(tip + np.array([rnd.uniform(-0.9, 0.9), rnd.uniform(-0.9, 0.9), rnd.uniform(-0.9, 0.9)]))
            at = pts[-1] + tip * rnd.uniform(-0.012, 0.01)
            sl = rnd.uniform(0.01, 0.018) * min(1.5, max(1.0, thick * 0.5))
            sr = 0.0013 * min(thick, 2.2)       # (a spikelet is not thickened as far as a ray: it would turn into a leaf)
            tube(m, [at, at + sd * sl * 0.5, at + sd * sl], [sr * 0.6, sr * 1.7, sr * 0.3], group, sides=3, sprite="papyrus_culm",
                 col=_tone(_mix(SPIKELET, colour, 0.3), rnd.uniform(0.8, 1.15)))


def wedge(m, rnd, rays=34, spread=0.62, age=0.5, colour=RAY, thick=2.6, radius=0.27):
    """A slice of a papyrus head, for a card: the rays that leave the hub near one plane, fanned ``spread`` radians
    wide about the card's axis. (The papyrus atlas still holds these cards and the clump cards; no model uses them
    since the heads became ray geometry: cut out of a card, rays this thin fill in to leaves a few metres off.)"""
    hub = np.zeros(3)
    x, z = np.array([1.0, 0.0, 0.0]), np.array([0.0, 0.0, 1.0])
    for k in range(rays):
        a = spread * ((k + rnd.uniform(0.2, 0.8)) / rays - 0.5)
        d = norm(Y * math.cos(a) + x * math.sin(a) + z * rnd.uniform(-0.1, 0.1))
        length = radius * rnd.uniform(0.66, 1.0) * (0.75 if age < 0.25 else 1.0)
        # (the rays of a card splay a little from its axis; the card itself droops on the plant)
        _ray(m, rnd, hub, d, length, (0.06 + 0.4 * age) * rnd.uniform(0.2, 1.2), x * rnd.uniform(-1.0, 1.0) - Y * 0.25, age, colour, thick, PAPYRUS)


def _linear(c, shade=1.0):
    """A drawn (sRGB) colour as the linear vertex colour of an untextured far shape (a little darker than the
    drawn colour: far off a head is half its own shadow)."""
    return tuple(0.62 * shade * x ** 2.2 for x in c)


def _ribbon(m, group, base, d, n, length, width, droop=0.0, segs=1, col=(1.0, 1.0, 1.0), tip_col=None, point=False):
    """A plain ribbon, nothing cut out of it: ``length`` along ``d`` from ``base``, ``width`` across, its upper face
    towards ``n``, bending ``droop`` radians away from that face (more towards its end). point: it narrows to a
    point (a far ray: one triangle a segment less). In a leaf atlas's group it takes the middle of the culm
    sprite, away from the sprite's edges, so no mip level makes holes in it; in ``grasses.FAR`` it has no texture.
    Returns (its end, the direction there)."""
    base = np.asarray(base, dtype=np.float64)
    t = norm(np.asarray(d, dtype=np.float64))
    n = np.asarray(n, dtype=np.float64)
    side = pl.side_of(t, n)
    if np.dot(np.cross(side, t), n) < 0:
        side = -side
    if group == grasses.FAR:
        uv = (0.5, 0.0, 0.5, 1.0)
    else:
        u0, v0, u1, v1 = pl.sprites()["papyrus_culm"]["uv"]
        uv = (0.5 * (u0 + u1), v0 + 0.15 * (v1 - v0), 0.5 * (u0 + u1), v1 - 0.15 * (v1 - v0))
    w0, phase = m.branch_at(base, m.next_phase())
    own = min(1.0, length / m.wind_ref)
    tip_col = col if tip_col is None else tip_col
    p, rows = base.copy(), []
    for q in range(segs + 1):
        f = q / segs
        if q:
            t = rot(t, side, -droop * (f ** 1.5 - ((q - 1) / segs) ** 1.5))
            p = p + t * (length / segs)
        c = tuple(a + (b - a) * f for a, b in zip(col, tip_col))
        wind = (w0 + (1.0 - w0) * own * f ** 1.3, 0.5 * f ** 0.8, phase)
        at = (uv[0], uv[1] + (uv[3] - uv[1]) * f)
        if point and q == segs:
            rows.append((m.vert(p, at, c, wind),))
        else:
            half = 0.5 * width * ((1.0 - f) if point else 1.0)
            rows.append((m.vert(p - side * half, at, c, wind), m.vert(p + side * half, at, c, wind)))
    for a, b in zip(rows, rows[1:]):
        if len(b) == 1:
            m.face(group, a[0], a[1], b[0])
        else:
            m.face(group, a[0], a[1], b[1], b[0])
    return p, t


def _strap(m, group, pts, width, face, col, tip_col):
    """A culm seen from far off: one flat ribbon along ``pts``, its width across ``face``, half as wide at the top."""
    side = norm(np.cross(np.asarray(pts[-1]) - np.asarray(pts[0]), face))
    rows = []
    for q, p in enumerate(pts):
        f = q / (len(pts) - 1)
        c = tuple(a + (b - a) * f for a, b in zip(col, tip_col))
        half = 0.5 * width * (1.0 - 0.5 * f)
        at = (0.5, f) if group == grasses.FAR else _culm_uv(f)
        rows.append((m.vert(np.asarray(p) - side * half, at, c), m.vert(np.asarray(p) + side * half, at, c)))
    for a, b in zip(rows, rows[1:]):
        m.face(group, a[0], a[1], b[1], b[0])


def _culm_uv(f):
    """The middle of the culm sprite, ``f`` of the way up it (see ``_ribbon``)."""
    u0, v0, u1, v1 = pl.sprites()["papyrus_culm"]["uv"]
    return (0.5 * (u0 + u1), v0 + (0.15 + 0.7 * f) * (v1 - v0))


def spray(m, rnd, hub, top, radius, age, rays, width, shade=1.0, threads=0, group=PAPYRUS, point=False):
    """A papyrus head of rays that are each a ribbon of their own, ``width`` metres wide, out of the hub in the
    directions a head of that age grows in, with ``threads`` of them forked at the tip. Geometry, not a cut-out
    card: rays this thin fill in to solid leaves in a card's smaller mip levels. Near the camera the ribbons are
    many and thin; further off they are few, wide and pointed (``point``), and in ``grasses.FAR`` untextured,
    shapes that stay whole pixels. age as ``umbel``'s."""
    side = pl.side_of(top)
    fwd = np.cross(top, side)
    lo, hi = (50, 88) if age < 0.25 else (-18, 86) if age < 0.75 else (-55, 55)
    s0, s1 = math.sin(math.radians(lo)), math.sin(math.radians(hi))
    tone = _linear if group == grasses.FAR else _tone
    colour = RAY if age < 0.75 else _mix(HEAD_OLD, RAY, 0.45)
    tip_colour = _mix(RAY_TIP, colour, 0.3) if age < 0.75 else _mix(HEAD_OLD, STRAW, 0.3)
    turn = rnd.uniform(0, TAU)
    for k in range(rays):
        az = turn + k * 2.39996 + rnd.uniform(-0.2, 0.2)
        elev = math.asin(s0 + (s1 - s0) * (k + rnd.random()) / rays)
        d = norm(top * math.sin(elev) + (side * math.cos(az) + fwd * math.sin(az)) * math.cos(elev))
        length = radius * rnd.uniform(0.7, 1.0) * (0.75 if age < 0.25 else 1.0)
        # (a ribbon is seen where it faces the eye: each is rolled its own way about its ray, and only a head
        # past its best, whose rays hang, has them face up and bend to the ground)
        n = UP if age >= 0.75 else rot(pl.side_of(d), d, rnd.uniform(0, math.pi))
        droop = (0.1 + 1.1 * age ** 1.5) * rnd.uniform(0.5, 1.2) * (0.35 + 0.65 * math.cos(elev))
        c = _vary(rnd_np(rnd), colour, 0.1)
        sh = shade * rnd.uniform(0.85, 1.08)
        # (darker at the hub, where the rays shade one another)
        end, t = _ribbon(m, group, hub, d, n, length, width, droop, 2 if droop > 0.45 else 1, tone(c, sh * (0.7 if point else 0.85)), tone(c, sh),
                         point=point)
        if k < threads:                         # the threads at its end, a fork of two
            at = end - t * length * 0.04
            for j in range(2):
                td = norm(t + np.array([rnd.uniform(-0.6, 0.6), rnd.uniform(-0.6, 0.6), rnd.uniform(-0.6, 0.6)]))
                _ribbon(m, group, at, td, n, length * rnd.uniform(0.28, 0.42), width * 0.6, 0.3 + age, 1, tone(tip_colour, sh))


def umbel(m, rnd, hub, top, down, radius=0.27, rays=140, age=0.5, colour=RAY, thick=1.0, group="leaf_papyrus"):
    """A papyrus head as it grows: thin rays out of the culm's tip, each ending in a few threads with brown
    spikelets among them, over a ring of short bracts. Real geometry, to be photographed (``bake``).

    top: the culm's direction at its tip. down: the way gravity pulls. age: 0 a new head, its rays upright and
    together like a shaving brush; 0.5 full grown, a globe; 1 past it, the rays hanging. thick: the rays'
    thickness against life (a head baked small needs them thicker to show at all).
    """
    side = pl.side_of(top, -down)
    fwd = np.cross(top, side)
    lo, hi = (50, 88) if age < 0.25 else (-20, 88) if age < 0.75 else (-45, 70)
    s0, s1 = math.sin(math.radians(lo)), math.sin(math.radians(hi))
    for k in range(rays):
        az = k * 2.39996 + rnd.uniform(-0.3, 0.3)
        elev = math.asin(s0 + (s1 - s0) * rnd.random())
        d = top * math.sin(elev) + (side * math.cos(az) + fwd * math.sin(az)) * math.cos(elev)
        length = radius * rnd.uniform(0.72, 1.0) * (0.75 if age < 0.25 else 1.0)
        bend = (0.2 + 1.5 * age ** 1.5) * rnd.uniform(0.6, 1.2) * (0.4 + 0.6 * math.cos(elev))
        _ray(m, rnd, hub, d, length, bend, down, age, colour, thick, group)
    for k in range(rnd.randint(5, 8)):              # the bracts under the rays
        az = TAU * k / 6 + rnd.uniform(-0.4, 0.4)
        d = norm(top * rnd.uniform(-0.2, 0.5) + side * math.cos(az) + fwd * math.sin(az))
        blade(m, rnd.choice(sprays.BLADES), hub - top * 0.01, d, top, rnd.uniform(0.06, 0.11) * (radius / 0.27), segs=3, cols=1, droop=rnd.uniform(0.3, 1.0),
              fold=0.0, width_scale=2.2, col=(0.66, 0.5, 0.34))


def rnd_np(rnd):
    """A numpy generator off a ``random.Random`` (the painter's colour helpers want one)."""
    return np.random.default_rng(rnd.getrandbits(32))


def culm_points(rnd, foot, out, up, height, lean, bend, broken=False, steps=8):
    """A papyrus culm's centre line: out of the clump at ``lean`` and arching a little further out; a broken one
    stands half way and then hangs. Returns (points, direction at the tip)."""
    d = norm(up * math.cos(lean) + out * math.sin(lean))
    if not broken:
        return arc(foot, d, height, bend, steps, toward=out - up * 0.3)
    low, t = arc(foot, d, height * 0.55, bend, steps // 2, toward=out - up * 0.3)
    high, t = arc(low[-1], norm(t * 0.25 + out * 0.6 - up * 0.75), height * 0.45, 0.5, steps // 2, toward=-up)
    return low + high[1:], t


def papyrus(m, rnd, culms=24, height=(2.6, 4.4), old=0.22, radius=0.34, thick=8.0, rays=110):
    """A clump of papyrus from the side, for the far cards: bare culms out of one foot, each ending in a head;
    some heads past their best, tawny and hanging; a few new culms still short, their heads tight; a dead culm or
    two, straw-coloured and broken; brown sheaths round the foot."""
    for k in range(culms):
        a = rnd.uniform(0, TAU)
        out = np.array([math.cos(a), 0.0, math.sin(a) * 0.5])
        young = rnd.random() < 0.18
        dead = (not young) and rnd.random() < 0.1
        tired = (not young) and (dead or rnd.random() < old)
        h = rnd.uniform(*height) * (0.55 if young else 1.0)
        pts, top = culm_points(rnd, out * radius * rnd.random(), out, Y, h, 0.26 * rnd.random() ** 0.8, rnd.uniform(0.05, 0.25) + (0.2 if tired else 0.0), dead)
        r = rnd.uniform(0.014, 0.02)
        colour = STRAW if dead else CULM_OLD if tired else _mix(CULM, (0.3, 0.4, 0.18), rnd.random())
        tube(m, pts, [r * (1.0 - 0.5 * i / (len(pts) - 1)) for i in range(len(pts))], PAPYRUS, sides=5, sprite="papyrus_culm",
             col=_tone(colour, rnd.uniform(0.8, 1.05)))
        umbel(m, rnd, pts[-1], top, -Y, radius=rnd.uniform(0.22, 0.3) * (0.6 if young else 1.0), rays=rays, age=0.1 if young else 0.95 if tired else rnd.uniform(0.4, 0.65),
              colour=HEAD_OLD if tired else RAY, thick=thick)
    for k in range(16):     # the brown sheaths round the foot
        a = rnd.uniform(0, TAU)
        out = np.array([math.cos(a), 0.0, math.sin(a) * 0.5])
        d = norm(Y + out * rnd.uniform(0.15, 0.6))
        blade(m, rnd.choice(sprays.BLADES), out * radius * rnd.random(), d, _faces_camera(d, rnd), rnd.uniform(0.35, 0.75), segs=4, cols=1,
              droop=rnd.uniform(0.2, 0.9), fold=0.0, width_scale=1.5, col=(0.66, 0.46, 0.3))




REED_CANE = (0.86, 0.8, 0.5)        # a reed's cane
REED_LEAF = (0.46, 0.74, 0.42)        # its grey-green leaves (times the blade's own colour)
REED_DEAD = (0.95, 0.8, 0.55)        # the dead ones low on the cane


def reed(m, rnd, canes=22, height=(2.3, 3.6), radius=0.32, plumes=0.7):
    """A stand of reeds from the side: upright canes with a leaf at every joint of their upper two thirds, held
    out and drooping, the lowest dead; a nodding plume on most."""
    for k in range(canes):
        a = rnd.uniform(0, TAU)
        out = np.array([math.cos(a), 0.0, math.sin(a) * 0.5])
        lean = 0.14 * rnd.random()
        h = rnd.uniform(*height)
        d = norm(Y * math.cos(lean) + out * math.sin(lean))
        pts, top = arc(out * radius * math.sqrt(rnd.random()), d, h, rnd.uniform(0.02, 0.2), 10, toward=out - Y * 0.2)
        tube(m, pts, [0.0065 * (1.0 - 0.5 * i / 10) for i in range(11)], "leaf_grass", sides=4, sprite="culm", col=REED_CANE)
        side = rnd.choice((-1, 1))
        y = h * rnd.uniform(0.22, 0.32)
        while y < h * 0.93:
            f = y / h
            i = min(int(f * 10), 9)
            at = pts[i] + (pts[i + 1] - pts[i]) * (f * 10 - i)
            t = norm(pts[i + 1] - pts[i])
            away = norm(np.array([side * 1.0, 0.0, rnd.uniform(-0.7, 0.7)]))
            ld = norm(t * math.cos(rnd.uniform(0.5, 0.95)) + away * math.sin(rnd.uniform(0.5, 0.95)))
            dead = f < 0.42 and rnd.random() < 0.7
            c = pl.leaf_tint(rnd, 1.0, spread=0.1)
            col = REED_DEAD if dead else (c[0] * REED_LEAF[0], c[1] * REED_LEAF[1], c[2] * REED_LEAF[2])
            blade(m, rnd.choice(sprays.BLADES), at, ld, _faces_camera(ld, rnd), rnd.uniform(0.36, 0.6) * (1.0 - 0.3 * f), segs=5, cols=2,
                  droop=rnd.uniform(0.5, 1.2) + (0.6 if dead else 0.0), fold=rnd.uniform(0.0, 0.25), twist=rnd.uniform(-0.8, 0.8), width_scale=1.5,
                  col=col)
            side, y = -side, y + rnd.uniform(0.16, 0.26)
        if rnd.random() < plumes:
            n = UP - top * float(np.dot(UP, top))
            blade(m, rnd.choice(("reed_plume_a", "reed_plume_b")), pts[-1] - top * 0.03, top, norm(n), rnd.uniform(0.3, 0.44), segs=3, cols=1,
                  droop=0.0, fold=0.0)


PADS = ("lily_pad_a", "lily_pad_b", "lily_pad_c")
LILY_WHITE = (1.0, 1.0, 0.97)        # Nymphaea lotus
LILY_BLUE = (0.66, 0.68, 1.0)        # Nymphaea nouchali var. caerulea


def lily_flower(m, rnd, at, colour=LILY_WHITE, size=0.075, stalk=0.1):
    """A water lily's flower standing ``stalk`` over ``at`` (a point on the water): three rings of pointed,
    cupped petals opening from flat to nearly upright round a brush of yellow stamens. size: a petal, m."""
    lod = m.lod
    top = at + UP * stalk + heading(rnd.uniform(0, TAU)) * stalk * 0.15
    if lod == 0:
        tube(m, [at - UP * 0.04, top], [0.006, 0.006], "leaf_grass", sides=3, sprite="culm", col=(0.36, 0.4, 0.22))
    saved, m.lod = m.lod, 0
    first = rnd.uniform(0, TAU)
    rings = (((10, 18, 1.0), (9, 44, 0.92), (7, 68, 0.78)), ((8, 22, 1.05), (6, 58, 0.9)), ((6, 35, 1.2),))[lod]
    for ring, (n, elev, scale) in enumerate(rings):
        for k in range(n):
            a = first + TAU * (k + 0.5 * ring + rnd.uniform(-0.12, 0.12)) / n
            d = heading(a, math.radians(elev + rnd.uniform(-6, 6)))
            shade = rnd.uniform(0.9, 1.0) * (0.92 if ring == 0 else 1.0)
            tip = (0.9, 0.92, 0.9) if ring == 0 and colour is LILY_WHITE else (1.0, 1.0, 1.0)
            blade(m, "lily_petal", top, d, UP, size * scale * rnd.uniform(0.9, 1.05) * (1.5 if lod == 2 else 1.0), segs=2 if lod == 0 else 1, cols=2 if lod < 2 else 1,
                  droop=-0.25, fold=0.35, col=tuple(colour[i] * tip[i] * shade for i in range(3)), width_scale=1.15 if lod == 0 else 1.5)
    for k in range((14, 6, 0)[lod]):       # the stamens
        d = heading(rnd.uniform(0, TAU), math.radians(rnd.uniform(58, 86)))
        blade(m, "lily_petal", top, d, UP, size * rnd.uniform(0.32, 0.45), segs=1, cols=1, droop=0.0, fold=0.0, col=(1.0, 0.72, 0.1), width_scale=0.55)
    m.lod = saved


def lily_raft(m, rnd, centre, pads=9, radius=0.44, flowers=(LILY_WHITE,), size=(0.26, 0.42), young=0.15):
    """Lily pads floating round ``centre`` in the plane across +z (the water, or a card seen from above):
    turned every way and overlapping a little, a young maroon one or two, and the ``flowers`` (their colours)
    standing among them. radius: of the raft, m. size: a pad across, m."""
    centre = np.asarray(centre, dtype=np.float64)
    placed = []
    for k in range(pads * 12):
        if len(placed) >= pads:
            break
        a, d = rnd.uniform(0, TAU), radius * math.sqrt(rnd.random())
        new = rnd.random() < young
        across = rnd.uniform(*size) * (0.6 if new else 1.0)
        at = centre + np.array([math.cos(a) * d, math.sin(a) * d, 0.0])
        if any(np.linalg.norm(at - q) < 0.4 * (across + other) for q, other in placed) or d + across * 0.5 > radius + 0.06:
            continue
        placed.append((at, across))
        if not m.keeps_leaf():
            continue
        saved, m.lod = m.lod, 0
        d2 = heading(rnd.uniform(0, TAU))
        c = pl.leaf_tint(rnd, 1.0, spread=0.08)
        blade(m, "lily_pad_young" if new else rnd.choice(PADS), at - d2 * across * 0.5 + UP * 0.0025 * len(placed), d2, UP, across * (m.grow if saved else 1.0),
              segs=1, cols=1, droop=0.0, fold=0.0, col=c)
        m.lod = saved
    for k, colour in enumerate(flowers):
        at, across = placed[(k * 3) % len(placed)]
        lily_flower(m, rnd, at + heading(rnd.uniform(0, TAU)) * across * 0.42, colour, size=rnd.uniform(0.065, 0.085), stalk=rnd.uniform(0.06, 0.14))


def _tuft(**kw):
    return lambda m, r: sprays.tuft(m, r, **kw)


#: name -> (builder(mesh, rnd), seed, card width m, card height m, pixels per metre); ``fitted`` sizes the cards
SUBJECTS = {
    "wedge_a": (lambda m, r: wedge(m, r), 291, 0.3, 0.4, 900),
    "wedge_b": (lambda m, r: wedge(m, r, rays=28, spread=0.5, age=0.6), 292, 0.3, 0.4, 900),
    "wedge_c": (lambda m, r: wedge(m, r, rays=40, spread=0.75, age=0.45), 295, 0.3, 0.4, 900),
    "wedge_young": (lambda m, r: wedge(m, r, rays=26, spread=0.3, age=0.1), 293, 0.2, 0.4, 900),
    "wedge_old": (lambda m, r: wedge(m, r, rays=24, spread=0.6, age=0.95, colour=HEAD_OLD), 294, 0.3, 0.4, 900),
    "tuft_papyrus_a": (lambda m, r: papyrus(m, r), 301, 2.4, 4.6, 220),
    "tuft_papyrus_b": (lambda m, r: papyrus(m, r, culms=28, old=0.35), 302, 2.4, 4.6, 220),
    "tuft_reed_a": (lambda m, r: reed(m, r), 311, 1.6, 3.8, 260),
    "tuft_reed_b": (lambda m, r: reed(m, r, canes=26, plumes=0.4), 312, 1.6, 3.8, 260),
    "tuft_bulrush_a": (_tuft(blades=110, length=(1.2, 2.1), radius=0.14, spread=0.2, droop=(0.03, 0.32), width=0.42, culms=6, culm_h=(1.2, 1.85),
                             heads=("typha_head",), head_len=(0.42, 0.5), culm_lean=0.12, tint=(0.5, 0.72, 0.46), culm_tint=GREEN_STEM,
                             culm_r=0.005), 321, 1.2, 2.3, 400),
    "tuft_bulrush_b": (_tuft(blades=120, length=(1.2, 2.2), radius=0.14, spread=0.2, droop=(0.03, 0.32), width=0.42, culms=3, culm_h=(1.2, 1.8),
                             heads=("typha_head",), head_len=(0.42, 0.5), culm_lean=0.12, tint=(0.54, 0.74, 0.46), culm_tint=GREEN_STEM,
                             culm_r=0.005), 322, 1.2, 2.3, 400),
    "tuft_miscanthus_a": (_tuft(blades=170, length=(0.8, 1.6), radius=0.15, spread=0.55, droop=(0.3, 1.1), width=0.32, culms=8, culm_h=(1.6, 2.25),
                                heads=("reed_plume_a", "reed_plume_b"), head_len=(0.2, 0.28), culm_lean=0.16, tint=(0.66, 0.8, 0.46),
                                culm_tint=(0.9, 0.95, 0.7), culm_r=0.003), 331, 1.6, 2.3, 400),
    "tuft_miscanthus_b": (_tuft(blades=180, length=(0.8, 1.65), radius=0.15, spread=0.55, droop=(0.3, 1.1), width=0.32, culms=5, culm_h=(1.5, 2.2),
                                heads=("reed_plume_a", "reed_plume_b"), head_len=(0.2, 0.28), culm_lean=0.16, tint=(0.72, 0.82, 0.48),
                                culm_tint=(0.9, 0.95, 0.7), culm_r=0.003), 332, 1.6, 2.3, 400),
    "tuft_sedge_a": (_tuft(blades=140, length=(0.35, 0.8), radius=0.1, spread=0.5, droop=(0.1, 0.6), width=0.24, culms=10, culm_h=(0.5, 0.9),
                           heads=("bristle",), head_len=(0.05, 0.07), culm_lean=0.3, tint=(0.52, 0.74, 0.42), culm_tint=GREEN_STEM), 341, 0.8, 0.9, 560),
    "tuft_sedge_b": (_tuft(blades=150, length=(0.35, 0.85), radius=0.1, spread=0.5, droop=(0.1, 0.6), width=0.24, culms=6, culm_h=(0.5, 0.85),
                           heads=("bristle",), head_len=(0.05, 0.07), culm_lean=0.3, tint=(0.58, 0.76, 0.44), culm_tint=GREEN_STEM), 342, 0.8, 0.9, 560),
    "tuft_hippo_a": (_tuft(blades=150, length=(0.45, 1.0), radius=0.28, spread=1.1, droop=(0.4, 1.3), width=0.55, tint=(0.4, 0.72, 0.36)),
                     351, 1.6, 0.9, 480),
    "tuft_hippo_b": (_tuft(blades=170, length=(0.45, 1.05), radius=0.28, spread=1.1, droop=(0.4, 1.3), width=0.55, tint=(0.44, 0.74, 0.38)),
                     352, 1.6, 0.9, 480),
    "lily_top_a": (lambda m, r: lily_raft(m, r, (0.0, 0.5, 0.0)), 361, 1.0, 1.0, 640),
    "lily_top_b": (lambda m, r: lily_raft(m, r, (0.0, 0.5, 0.0), pads=8, flowers=(LILY_BLUE, LILY_BLUE)), 362, 1.0, 1.0, 640),
    "fan_a": (lambda m, r: _fan_card(401)(m, r), 401, 2.0, 1.6, 400),
    "fan_b": (lambda m, r: _fan_card(402, (0.96, 0.98, 0.9))(m, r), 402, 2.0, 1.6, 400),
    "frond_date_a": (lambda m, r: _frond(m, r), 371, 0.9, 3.2, 330),
    "frond_date_b": (lambda m, r: _frond(m, r, pairs=64), 372, 0.9, 3.2, 330),
    "spray_jackal_a": (lambda m, r: sprays.spray_leafy(m, r, ("oval_a", "oval_b", "oval_c", "oval_d"), (0.07, 0.1), gap=0.024, tint=(0.5, 0.64, 0.46)),
                       381, 0.7, 0.76, 680),
    "spray_jackal_b": (lambda m, r: sprays.spray_leafy(m, r, ("oval_a", "oval_b", "oval_c", "oval_d"), (0.07, 0.1), gap=0.028, tint=(0.5, 0.64, 0.46),
                                                       turned=0.05, turned_tint=(1.5, 1.0, 0.5)), 382, 0.7, 0.76, 680),
    "spray_berry_a": (lambda m, r: sprays.spray_leafy(m, r, ("oval_b", "oval_c", "oval_d"), (0.1, 0.14), gap=0.045, length=0.52, paired=True,
                                                      tint=(0.6, 0.78, 0.66)), 391, 0.8, 0.8, 640),
    "spray_berry_b": (lambda m, r: sprays.spray_leafy(m, r, ("oval_b", "oval_c", "oval_d"), (0.1, 0.14), gap=0.05, length=0.52, paired=True,
                                                      tint=(0.62, 0.8, 0.66), turned=0.04, turned_tint=(1.5, 0.7, 0.5)), 392, 0.8, 0.8, 640),
}

#: the cards that fill the screen when you stand among them: baked larger
TALL = ("tuft_papyrus", "tuft_reed", "tuft_bulrush", "tuft_miscanthus", "frond_date", "fan_")
#: cards whose builder lies in the card's plane round a point half way up it (seen from above): not fitted
FIXED = ("lily_top",)


def _frond(m, rnd, pairs=70):
    import bake
    bake.frond(m, rnd, length=3.2, pairs=pairs, longest=0.5)


def fitted(subjects, pixels=640, tall=1000, margin=0.015):
    """``subjects`` with each card sized to what its builder makes (``sprays.fitted``), the tall ones larger."""
    out = {}
    for name, (fn, seed, w, h, ppm) in subjects.items():
        if name.startswith(FIXED):
            out[name] = (fn, seed, w, h, ppm)
            continue
        m = pl.Mesh()
        fn(m, random.Random(seed))
        lo, hi = m.bounds()
        w = 2.0 * max(abs(float(lo[0])), abs(float(hi[0]))) + 2 * margin
        h = float(hi[1]) + margin
        out[name] = (fn, seed, w, h, (tall if name.startswith(TALL) else pixels) / max(w, h))
    return out


# ------------------------------------------------------------------------------------------------ grasses

#: how far above its root a water lily's pads lie (m): the depth of the water the scene must give it
LILY_DEPTH = 0.5
#: the top of the lily tuft's full-detail level (its highest pad): the engine scales a tuft by this, so it must be exact
LILY_TOP = LILY_DEPTH + 0.012 + 9 * 0.0025
Grass = grasses.Grass

grasses.GRASSES.clear()
grasses.GRASSES.update({g.name: g for g in (
    Grass("papyrus", "Cyperus papyrus",
          "Papyrus: bare green culms twice a man's height, each ending in a round mop of thin rays. It walls the channels.",
          ("tuft_papyrus_a", "tuft_papyrus_b"), (3.2, 4.6), 1.0, lean=0.14, foot=0.05, far_height=0.92, far_width=0.1, far_reach=0.4),
    Grass("reed", "Phragmites australis",
          "Common reed: a dense stand of upright canes, leaves all the way up them, with nodding feathery plumes.",
          ("tuft_reed_a", "tuft_reed_b"), (2.4, 3.6), 0.75, lean=0.12, foot=0.06, far_height=0.85, far_width=0.07, far_reach=0.4),
    Grass("bulrush", "Typha capensis",
          "Bulrush: a sheaf of stiff strap leaves man-high, with brown velvet spikes on straight stems among them.",
          ("tuft_bulrush_a", "tuft_bulrush_b"), (1.6, 2.3), 0.7, lean=0.14, foot=0.06, far_height=0.85, far_width=0.08, far_reach=0.4),
    Grass("miscanthus", "Miscanthus junceus",
          "Swamp grass: a dense tussock of wiry, rush-like leaves under silvery plumes, where the flood is shallow.",
          ("tuft_miscanthus_a", "tuft_miscanthus_b"), (1.5, 2.2), 0.8, lean=0.2, far_height=0.62, far_width=0.07),
    Grass("sedge", "Schoenoplectus, Cyperus and Eleocharis species",
          "Floodplain sedge: knee-high tufts of thin green stems with small brown heads, standing in a sheet of water.",
          ("tuft_sedge_a", "tuft_sedge_b"), (0.5, 0.9), 0.45, lean=0.26, foot=0.08, far_height=0.7, far_width=0.12, far_reach=0.4),
    Grass("hippo_grass", "Vossia cuspidata",
          "Hippo grass: broad bright blades standing out of the water from floating stems, along the channels' edges.",
          ("tuft_hippo_a", "tuft_hippo_b"), (0.5, 0.95), 0.6, lean=0.4, foot=0.2, far_height=0.8, far_width=0.2, far_reach=0.5),
    Grass("lily", "Nymphaea nouchali var. caerulea, N. lotus",
          f"Water lily: round floating pads with white and violet flowers. Its pads lie {LILY_DEPTH} m above its root.",
          ("lily_top_a", "lily_top_b"), (LILY_TOP, LILY_TOP), 1.0),
)})

_tuft_mesh = grasses.build_mesh
#: the linear colour of a far lily pad (no texture out there)
LILY_FAR = (0.02, 0.036, 0.01)


def lily_mesh(lod, seed=1):
    """The water lily's "tuft": pads lying ``LILY_DEPTH`` above the origin (the bed of the shelf it grows on, so at
    the water line) and flowers standing just over them. Level 0: nine pads, two flowers of two crossed cards and a
    rosette. Level 1: one card of a raft of pads seen from above (the greener of the two
    baked: across a lagoon the other's young maroon pads turn the whole field red). Levels 2 and 3: five, then three plain six-sided
    pads with no texture. The engine scales every level by level 0's height."""
    rnd = random.Random(seed * 977 + lod)
    m = pl.Mesh()
    z = LILY_DEPTH + 0.012
    top = LILY_DEPTH + 0.13
    if lod == 0:
        m.wind_ref = 40.0       # (pads lie on the water: they do not flutter)
        lily_raft(m, rnd, (0.0, 0.0, z), pads=9, radius=0.8, flowers=())
    elif lod == 1:
        d2 = heading(0.0)
        blade(m, "lily_top_b", np.array([0.0, 0.0, z]) - d2 * 0.85, d2, UP, 1.7, segs=1, cols=1, droop=0.0, fold=0.0)
    else:
        for k in range(5 if lod == 2 else 3):
            a, d = TAU * k / (5 if lod == 2 else 3) + 0.4, 0.5 if lod == 2 else 0.42
            r = rnd.uniform(0.25, 0.32) * (1.0 if lod == 2 else 1.5)
            shade = rnd.uniform(0.85, 1.15)
            c = tuple(x * shade for x in LILY_FAR)
            rim = [m.vert((math.cos(a) * d + math.cos(TAU * j / 6) * r, math.sin(a) * d + math.sin(TAU * j / 6) * r, z), (0.5, 0.5), c) for j in range(6)]
            m.face(grasses.FAR, rim[0], rim[1], rim[2], rim[3])
            m.face(grasses.FAR, rim[0], rim[3], rim[4], rim[5])
    return m


def papyrus_mesh(lod, seed=1):
    """The papyrus tuft of the ``GrassLayer`` that walls the channels: seven culms and their heads as geometry, the
    same seven at every level, and nothing cut out of a card at any (thin rays cut out of a card fill in to leaves
    a few metres off). Level 0: three-sided culms, heads of thin ray ribbons round shorter, darker ones. Further
    off culms are flat straps and heads fewer, wider, pointed rays with no texture (six culms of twenty-two rays, four
    of eleven, three of six)."""
    plan = random.Random(seed * 613 + 5)
    m = pl.Mesh()
    tall = grasses.GRASSES["papyrus"].height[1]
    count = 7
    keep = (7, 6, 4, 3)[lod]
    for k in range(count):
        rnd = random.Random(plan.getrandbits(30))
        out = heading(k * 2.39996 + rnd.uniform(-0.4, 0.4))
        young = k == 5
        tired = k == 3
        h = tall * (1.0 if k == 0 else 0.55 if young else rnd.uniform(0.66, 0.96))
        foot = out * 0.42 * math.sqrt((k + 0.5) / count)
        pts, top = culm_points(rnd, foot, out, UP, h - 0.3, 0.2 * ((k + 0.5) / count) ** 0.7 * rnd.uniform(0.5, 1.2),
                               rnd.uniform(0.05, 0.25) + (0.2 if tired else 0.0), steps=(4, 3, 2, 1)[lod])
        colour = CULM_OLD if tired else _mix(CULM, (0.3, 0.4, 0.18), rnd.random())
        shade = rnd.uniform(0.8, 1.05)
        size_r = rnd.uniform(0.3, 0.4) * (0.6 if young else 1.0)
        age = 0.1 if young else 0.95 if tired else rnd.uniform(0.4, 0.65)
        if k >= keep:
            continue
        if lod == 0:
            r = rnd.uniform(0.014, 0.02)
            tube(m, pts, [r * (1.0 - 0.5 * i / (len(pts) - 1)) for i in range(len(pts))], PAPYRUS, sides=3, sprite="papyrus_culm", col=_tone(colour, shade))
            spray(m, rnd, pts[-1], top, size_r * 0.6, age, 8 if young else 12, 0.013, shade * 0.72)
            spray(m, rnd, pts[-1], top, size_r, age, 16 if young else 28, 0.007, shade, threads=3)
        else:
            width = (0.03, 0.055, 0.1)[lod - 1]
            _strap(m, grasses.FAR, pts, width, heading(rnd.uniform(0, TAU)), _linear(colour, shade * 0.7), _linear(colour, shade))
            spray(m, rnd, pts[-1], top, size_r * (1.1, 1.2, 1.4)[lod - 1], age, (22, 11, 6)[lod - 1], (0.02, 0.045, 0.1)[lod - 1], shade,
                  group=grasses.FAR, point=True)
    return m


def build_grass(name, lod=0, seed=1):
    """A grass of this set as a game tuft (``grasses.build_mesh``, with the lily's and the papyrus's own meshes)."""
    return lily_mesh(lod, seed) if name == "lily" else papyrus_mesh(lod, seed) if name == "papyrus" else _tuft_mesh(name, lod, seed)


grasses.build_mesh = build_grass


# ------------------------------------------------------------------------------------------------ species

pl.SPECIES.clear()
_tree, _bush = flora._tree, flora._bush
_plain_build_mesh = pl.build_mesh
#: the variant being built (a species picks its scan, its size and its turn by it)
SEED = 1


def build_mesh(name, seed=1, lod=0):
    """``plants.build_mesh``, noting which variant is asked for."""
    global SEED
    SEED = seed
    return _plain_build_mesh(name, seed, lod)


pl.build_mesh = build_mesh


def _card_height(name):
    """The height (m) of baked card ``name`` as ``fitted`` sizes it."""
    if name not in _card_heights:
        _card_heights[name] = fitted({name: SUBJECTS[name]})[name][3]
    return _card_heights[name]


_card_heights = {}


@species("papyrus_clump", "Cyperus papyrus", "shrub",
         "Papyrus up close: a clump of bare three-sided culms twice a man's height, each ending in a round mop of "
         "thin rays; new heads tight and upright, old ones tawny and hanging, a dead culm broken over.", seeds=(1, 2, 3, 4))
def papyrus_clump(m, rnd):
    lod = m.lod
    culms = rnd.randint(19, 25)
    spread = rnd.uniform(0.35, 0.5)
    for k in range(culms):
        a = k * 2.39996 + rnd.uniform(-0.4, 0.4)
        out = heading(a)
        young = rnd.random() < 0.18
        dead = (not young) and rnd.random() < 0.06
        tired = (not young) and (dead or rnd.random() < 0.22)
        h = rnd.uniform(2.9, 4.6) * (0.55 if young else 1.0)
        foot = out * spread * math.sqrt((k + 0.5) / culms) - UP * 0.15
        pts, top = culm_points(rnd, foot, out, UP, h, 0.24 * ((k + 0.5) / culms) ** 0.7 * rnd.uniform(0.6, 1.2), rnd.uniform(0.05, 0.25) + (0.2 if tired else 0.0),
                               dead, steps=5 if lod == 0 else 4)
        r = rnd.uniform(0.014, 0.021)
        colour = STRAW if dead else CULM_OLD if tired else _mix(CULM, (0.3, 0.4, 0.18), rnd.random())
        shade = rnd.uniform(0.8, 1.05)
        size_r = rnd.uniform(0.28, 0.38) * (0.6 if young else 1.0)
        age = 0.1 if young else 0.95 if tired else rnd.uniform(0.4, 0.65)
        if lod == 2 and k % 2:
            continue
        with m.shoot(foot, h, power=1.7):
            saved, m.lod = m.lod, 0         # (levels of detail are made here)
            tube(m, pts, [r * (1.0 - 0.5 * i / (len(pts) - 1)) for i in range(len(pts))], PAPYRUS, sides=3, sprite="papyrus_culm", col=_tone(colour, shade))
            # the head: every ray a ribbon of its own, and shorter, wider, darker ones inside them for its mass.
            # Nothing is cut out of a card (thin rays fill in to leaves in a card's smaller mip levels, a few
            # metres off already); further off the rays are fewer, wider and pointed
            if lod == 0:
                spray(m, rnd, pts[-1], top, size_r * 0.6, age, 12 if young else 22, 0.012, shade * 0.72)
                spray(m, rnd, pts[-1], top, size_r, age, 30 if young else 56, 0.0065, shade, threads=4 if young else 6)
            elif lod == 1:
                spray(m, rnd, pts[-1], top, size_r * 1.05, age, 16 if young else 30, 0.013, shade, point=True)
            else:
                spray(m, rnd, pts[-1], top, size_r * 1.12, age, 14, 0.03, shade, point=True)
            m.lod = saved
    if lod < 2:
        for k in range(10 if lod == 0 else 5):     # the brown sheaths round the foot
            a = rnd.uniform(0, TAU)
            d = norm(UP + heading(a) * rnd.uniform(0.15, 0.6))
            saved, m.lod = m.lod, 0
            blade(m, rnd.choice(sprays.BLADES), heading(a) * spread * rnd.random(), d, heading(a), rnd.uniform(0.4, 0.8), segs=3, cols=1,
                  droop=rnd.uniform(0.2, 0.9), fold=0.0, width_scale=1.6, col=(0.66, 0.46, 0.3))
            m.lod = saved


#: a fan leaf's blade as it lies in a baked card: the stalk's end this far up the card (m), for a blade of radius 1
FAN_HUB_Y = 0.5
FAN_SPAN = math.radians(232)


def fan_leaf(m, rnd, hub, forward, normal, radius, segments=30, fold=0.5, droop=0.25, pleat=0.75, col=(1.0, 1.0, 1.0), dead=False, steps=1):
    """A fan palm's leaf blade as geometry: stiff segments out of the stalk's end over two thirds of a circle,
    joined and pleated for the inner half of their length, free and pointed beyond; the whole blade folded up
    along its middle like a half-open book and bent over at its end (a costapalmate leaf).

    forward: the way the stalk points (the blade's middle runs on along it). normal: the blade's upper side.
    radius: the longest segment's length, m. fold: how far each half stands up from flat, radians. droop: how far
    the blade's end hangs below the hub, as a share of the radius. pleat: the folds' depth against their width.
    dead: a dry leaf, its segments closed up and hanging. steps: rings of the joined part.
    """
    rec = pl.sprites()
    group = "leaf_" + rec["fan_strip_a"]["atlas"]
    f = norm(np.asarray(forward, dtype=np.float64))
    n = np.asarray(normal, dtype=np.float64)
    n = norm(n - f * float(n @ f))
    s = np.cross(f, n)
    w0, phase = m.branch_at(hub, m.next_phase())
    own = min(1.0, radius / m.wind_ref)
    span = FAN_SPAN * (0.6 if dead else 1.0)
    half = span / segments / 2

    def point(r, theta, lift):
        side, ahead = math.sin(theta), math.cos(theta)
        p = hub + f * (r * ahead) + s * (r * side * math.cos(fold)) + n * (r * abs(side) * math.sin(fold))
        return p - n * (droop * radius * (r / radius) ** 2) + n * lift

    def vert(r, theta, lift, u, v, c):
        out = min(1.0, r / radius)
        return m.vert(point(r, theta, lift), (u, v), c, (w0 + (1.0 - w0) * own * out ** 1.3, out ** 0.8 * (0.35 + 0.65 * abs(math.sin(theta))), phase))

    for k in range(segments):
        theta = -span / 2 + span * (k + 0.5) / segments
        reach = radius * (1.0 - 0.3 * (abs(theta) / (FAN_SPAN / 2)) ** 2) * rnd.uniform(0.9, 1.0)
        joined = reach * rnd.uniform(0.5, 0.6)
        strip = rec[rnd.choice(("fan_strip_a", "fan_strip_b"))]
        u0, v0, u1, v1 = strip["uv"]
        shade = rnd.uniform(0.85, 1.08)
        c = (col[0] * shade, col[1] * shade, col[2] * shade)
        r0 = radius * 0.03
        rings = [r0 + (joined - r0) * i / steps for i in range(steps + 1)]
        tip_theta = theta + rnd.uniform(-0.3, 0.3) * half
        hang = rnd.uniform(0.0, 0.1) * radius * (2.5 if dead else 1.0)
        for flank in (-1, 1):
            edge = theta + flank * half
            lines = []
            for r in rings:
                depth = pleat * r * half
                v = v0 + (v1 - v0) * r / reach
                lines.append((vert(r, edge, -depth * 0.5, u0, v, c), vert(r, theta, depth * 0.5, u1, v, c)))
            for i in range(steps):
                (a0, b0), (a1, b1) = lines[i], lines[i + 1]
                m.face(group, *((a0, b0, b1, a1) if flank < 0 else (b0, a0, a1, b1)))
            tip = m.vert(point(reach, tip_theta, 0.0) - n * hang, ((u0 + u1) / 2, v1), (c[0] * 1.05, c[1], c[2] * 0.9),
                         (w0 + (1.0 - w0) * own, 0.5 + 0.5 * abs(math.sin(theta)), phase))
            a1, b1 = lines[-1]
            m.face(group, *((a1, b1, tip) if flank < 0 else (b1, a1, tip)))


def _fan_card(seed, colour=(1.0, 1.0, 1.0)):
    """A fan leaf lying in a card, seen from above, with the end of its stalk."""
    def build(m, r):
        hub = np.array([0.0, FAN_HUB_Y, 0.0])
        tube(m, [hub - Y * FAN_HUB_Y, hub - Y * 0.2, hub + Y * 0.3], [0.03, 0.028, 0.012], "leaf_palm", sides=5, sprite="stalk", col=(1.0, 0.95, 0.8))
        fan_leaf(m, r, hub, Y, np.array([0.0, 0.0, 1.0]), 1.0, segments=44, fold=0.12, droop=0.05, col=colour, steps=3)
    return build


def fan(m, rnd, hub, direction, size, droop=0.3, col=(1.0, 1.0, 1.0), dead=False):
    """One fan palm leaf at the end of its stalk: real pleated segments at full detail, a baked card of them
    further off. size: the blade's radius, m."""
    side = np.cross(direction, UP)
    side = norm(side) if np.linalg.norm(side) > 1e-4 else heading(rnd.uniform(0, TAU))
    normal = rot(norm(np.cross(side, direction)), direction, rnd.uniform(-0.4, 0.4))
    if not m.keeps_leaf():
        return
    saved = (m.lod, m.leaves)
    if m.lod == 0:
        fan_leaf(m, rnd, hub, direction, normal, size, segments=30, fold=rnd.uniform(0.4, 0.65) + (0.5 if dead else 0.0), droop=droop, col=col, dead=dead)
    else:
        sprite = rnd.choice(("fan_a", "fan_b"))
        ch = _card_height(sprite)
        pl.sprites()[sprite]["hub"] = [0.5, FAN_HUB_Y / ch]
        m.lod = 0       # (this leaf is already chosen and sized)
        pl.palmate(m, sprite, hub, normal, direction, ch * size * m.grow, droop=droop + 0.25, grid=2 if saved[0] == 1 else 1, col=col)
        m.lod, m.leaves = saved


def fan_crown(m, rnd, crown, top, r, count, stalk=(1.0, 1.4), size=(0.8, 1.0), skirt=0.28):
    """A head of fan leaves round ``crown``: the newest upright in the middle, the oldest hanging, dead and brown,
    against the trunk (``skirt``: the share that are dead)."""
    for i in range(count):
        a = i * 2.39996 + rnd.uniform(-0.15, 0.15)
        age = i / max(1, count - 1)
        dead = age > 1.0 - skirt
        elev = math.radians(82 - 100 * age ** 1.15 + rnd.uniform(-8, 8) - (38 if dead else 0))
        d = heading(a, elev)
        length = rnd.uniform(*stalk) * (0.6 if age < 0.12 else 1.0)
        base = crown + top * (0.3 - 0.45 * age) + heading(a) * r * 0.7
        pts, tip = arc(base, d, length, rnd.uniform(0.1, 0.35) + (0.5 if dead else 0.0), 3)
        c = pl.leaf_tint(rnd, 0.62 + 0.38 * (1 - abs(age - 0.4)), spread=0.06)
        col = (1.5, 1.12, 0.78) if dead else (c[0] * 0.98, c[1] * 1.0, c[2] * 1.06)
        with m.shoot(base, length + 1.0, power=1.2):
            if m.lod < 2:
                tube(m, pts, [0.03, 0.024, 0.019, 0.015], "leaf_palm", sides=4 if m.lod == 0 else 3, sprite="stalk", col=(0.95, 0.75, 0.55) if dead else (1.0, 1.0, 0.85))
            fan(m, rnd, pts[-1], tip, rnd.uniform(*size) * (0.6 if age < 0.12 else 0.85 if dead else 1.0), droop=0.3 + (0.45 if dead else 0.25 * age), col=col, dead=dead)


@species("fan_palm", "Hyphaene petersiana", "palm",
         "The real fan palm: one tall grey trunk, ringed, often swollen above its middle, and a round head of stiff "
         "pleated grey-green fans over a skirt of dead ones. It stands above everything else on an island.", seeds=(1, 2, 3))
def fan_palm(m, rnd):
    h = rnd.uniform(9.0, 15.0)
    r = rnd.uniform(0.17, 0.22)
    lean = rnd.uniform(0.0, 0.1)
    pts, top = arc((0, 0, -0.2), heading(rnd.uniform(0, TAU), math.pi / 2 - lean), h + 0.2, -lean * rnd.uniform(0.3, 1.0), 12)
    bulge = rnd.uniform(0.55, 0.72)
    radii = [r * (1.6 if k == 0 else 1.12 if k == 1 else 1.0) * (1.0 + 0.4 * math.exp(-((k / 12 - bulge) / 0.12) ** 2)) * (1.0 - 0.15 * k / 12) for k in range(13)]
    tube(m, pts, radii, "bark_fanpalm", sides=12, tile=1.0)
    m.trunk = (r * 1.25, "bark_fanpalm", 1.0)
    tube(m, [pts[-1], pts[-1] + top * 0.5], [radii[-1], r * 0.3], "bark_fanpalm", sides=8, tile=1.0, cap=True)
    if m.lod < 2:       # the cut and broken leaf bases under the head
        pl.frond_stubs(m, rnd, pts[-3:], radii[-1], 26, shed=0.2, length=(0.25, 0.5))
    fan_crown(m, rnd, pts[-1], top, r, rnd.randint(32, 38), stalk=(1.3, 1.9), size=(1.05, 1.35))


@species("fan_palm_young", "Hyphaene petersiana", "shrub",
         "A young fan palm, years before it has a trunk: a head-high thicket of fans straight out of the ground.", seeds=(1, 2, 3))
def fan_palm_young(m, rnd):
    fan_crown(m, rnd, np.array([0.0, 0.0, 0.05]), UP, 0.25, rnd.randint(10, 14), stalk=(1.1, 2.2), size=(0.75, 1.0), skirt=0.14)


def date_head(m, rnd, crown, top, r, count, length=(2.7, 3.5), skirt=0.22):
    """A head of feather fronds round ``crown``: the newest upright, the rest arching out and down, the oldest
    dead, tawny and hanging against the stem (``skirt``: the share that are)."""
    for i in range(count):
        a = i * 2.39996 + rnd.uniform(-0.12, 0.12)
        age = i / max(1, count - 1)
        dead = age > 1.0 - skirt and rnd.random() < 0.8
        elev = math.radians(84 - 118 * age ** 1.2 + rnd.uniform(-7, 7) - (28 if dead else 0))
        base = crown + top * (0.4 - 0.55 * age) + heading(a) * r * (0.4 + 0.5 * age)
        c = pl.leaf_tint(rnd, 0.55 + 0.45 * (1 - abs(age - 0.45)), spread=0.07)
        col = (1.05, 0.72, 0.4) if dead else (c[0] * 0.95, c[1] * 0.84, c[2] * 0.7)
        blade(m, rnd.choice(("frond_date_a", "frond_date_b")), base, heading(a, elev), UP,
              rnd.uniform(*length) * (0.65 if age < 0.1 else 0.85 if dead else 1.0), segs=7, cols=2,
              droop=rnd.uniform(0.6, 1.0) + 0.5 * age + (0.5 if dead else 0.0), fold=rnd.uniform(0.3, 0.5), twist=rnd.uniform(-0.6, 0.6) * age, col=col,
              droop_power=1.7)


@species("wild_date_palm", "Phoenix reclinata", "palm",
         "The wild date palm of the island edge: a clump of slender, leaning stems rough with old leaf bases, curving "
         "up and away from each other, each with a full head of arching feather fronds over a skirt of dead ones, "
         "and suckers coming up round their feet.", seeds=(1, 2, 3))
def wild_date_palm(m, rnd):
    stems = rnd.randint(4, 6)
    first = rnd.uniform(0, TAU)
    for s in range(stems):
        az = first + TAU * (s + rnd.uniform(-0.3, 0.3)) / stems
        h = rnd.uniform(2.6, 7.5) * (1.0 if s else 1.15)
        r = rnd.uniform(0.11, 0.15)
        lean = rnd.uniform(0.2, 0.6) * (0.4 if s == 0 else 1.0)
        pts, top = arc(heading(az) * 0.3 - UP * 0.2, heading(az, math.pi / 2 - lean), h + 0.2, -lean * rnd.uniform(0.5, 1.0), 8)
        tube(m, pts, [r * (1.5 if k == 0 else 1.0 + 0.25 * (k / 8) ** 3) for k in range(9)], "bark_date", sides=8, tile=0.8)
        tube(m, [pts[-1], pts[-1] + top * 0.45], [r * 1.2, r * 0.25], "bark_date", sides=6, tile=0.8, cap=True)
        if m.lod == 0:      # the old leaf bases all the way up
            pl.frond_stubs(m, rnd, pts, r, int(h * 9), shed=0.3, length=(0.12, 0.3))
        elif m.lod == 1:
            pl.frond_stubs(m, rnd, pts[-4:], r, int(h * 3), shed=0.3, length=(0.12, 0.3))
        date_head(m, rnd, pts[-1], top, r, rnd.randint(22, 28))
    for s in range(rnd.randint(2, 3)):      # suckers: heads with no stem yet
        az = first + TAU * (s + 0.5 + rnd.uniform(-0.2, 0.2)) / 3
        date_head(m, rnd, heading(az) * rnd.uniform(0.5, 0.8) + UP * 0.1, norm(UP + heading(az) * 0.3), 0.08, rnd.randint(7, 10), length=(1.5, 2.3), skirt=0.1)
    m.trunk = (0.48, "bark_date", 0.8)


@species("lily_patch", "Nymphaea lotus, N. nouchali var. caerulea", "shrub",
         f"Water lilies up close: a raft of round, waxy, split pads lying on the water {LILY_DEPTH} m over its root, "
         "new leaves still maroon, and the white night lily's or the blue day lily's flowers standing a hand above them.",
         seeds=(1, 2, 3, 4))
def lily_patch(m, rnd):
    m.wind_ref = 40.0           # (pads lie on the water: they do not flutter)
    blue = SEED % 2 == 0
    kind = LILY_BLUE if blue else LILY_WHITE
    lily_raft(m, rnd, (0.0, 0.0, LILY_DEPTH + 0.012), pads=rnd.randint(11, 15), radius=rnd.uniform(0.9, 1.15),
              flowers=(kind,) * rnd.randint(1, 3) if m.lod < 2 else (kind,), size=(0.22, 0.4) if blue else (0.28, 0.46))
    m.wind = [(0.0, 0.0, 0.0)] * len(m.wind)        # nothing of a lily rides the wind


#: what a bulrush's and a reed's leaves are tinted (times the blade sprite's own colour)
RUSH = (0.5, 0.7, 0.46)


@species("bulrush_clump", "Typha capensis", "shrub",
         "Bulrush up close: fans of stiff, narrow, strap leaves taller than a man, standing straight out of the "
         "water, and among them the brown velvet cigar heads on their own stalks.", seeds=(1, 2, 3))
def bulrush_clump(m, rnd):
    lod = m.lod
    shoots = rnd.randint(17, 23)
    for k in range(shoots):
        if lod == 2 and k % 2:
            continue
        a = k * 2.39996 + rnd.uniform(-0.4, 0.4)
        foot = heading(a) * 0.5 * math.sqrt((k + 0.5) / shoots) - UP * 0.12
        plane = heading(rnd.uniform(0, TAU))
        face = np.cross(plane, UP)
        tall = rnd.uniform(1.5, 2.4)
        n = rnd.randint(5, 7) if lod == 0 else 4 if lod == 1 else 3
        with m.shoot(foot, tall, power=1.8):
            saved, m.lod = m.lod, 0         # (levels of detail are made here)
            for j in range(n):
                t = j / (n - 1) - 0.5
                d = norm(UP + plane * t * rnd.uniform(0.35, 0.6) + heading(a) * 0.1 + face * rnd.uniform(-0.08, 0.08))
                c = pl.leaf_tint(rnd, 1.0, spread=0.08)
                dead = rnd.random() < 0.1
                col = (0.92, 0.76, 0.5) if dead else (c[0] * RUSH[0], c[1] * RUSH[1], c[2] * RUSH[2])
                blade(m, rnd.choice(sprays.BLADES), foot, d, face, tall * rnd.uniform(0.7, 1.0) * (1.0 - 0.5 * abs(t)), segs=5 if lod == 0 else 3, cols=1,
                      droop=rnd.uniform(0.02, 0.3) + (0.8 if dead else 0.0), fold=0.0, twist=rnd.uniform(-1.4, 1.4), width_scale=0.5 * (1.5 if lod == 2 else 1.0),
                      col=col)
            if rnd.random() < 0.4:         # a head on its own round stalk
                h = tall * rnd.uniform(0.72, 0.9)
                pts, top = arc(foot, norm(UP + heading(a) * 0.06), h, rnd.uniform(0.0, 0.08), 3)
                tube(m, pts, [0.007, 0.0065, 0.006, 0.005], "leaf_grass", sides=3, sprite="culm", col=GREEN_STEM)
                side = pl.side_of(top)
                for q in range(2):
                    blade(m, "typha_head", pts[-1] - top * 0.02, top, rot(side, top, math.pi / 2 * q), rnd.uniform(0.4, 0.5), segs=1, cols=1, droop=0.0,
                          fold=0.0)
            m.lod = saved


@species("reed_stand", "Phragmites australis", "shrub",
         "Reeds up close: a stand of thin jointed canes well over head height, a long grey-green leaf held out at "
         "every joint and the dead ones hanging below, most with a nodding purple-brown plume.", seeds=(1, 2, 3))
def reed_stand(m, rnd):
    lod = m.lod
    canes = rnd.randint(30, 38)
    for k in range(canes):
        if lod == 2 and k % 2:
            continue
        a = k * 2.39996 + rnd.uniform(-0.5, 0.5)
        out = heading(a)
        foot = out * 0.6 * math.sqrt((k + 0.5) / canes) - UP * 0.12
        h = rnd.uniform(2.4, 3.8)
        lean = 0.16 * rnd.random()
        steps = 6 if lod == 0 else 3
        pts, top = arc(foot, norm(UP * math.cos(lean) + out * math.sin(lean)), h, rnd.uniform(0.02, 0.2), steps, toward=out - UP * 0.2)
        with m.shoot(foot, h, power=1.7):
            saved, m.lod = m.lod, 0
            tube(m, pts, [0.0075 * (1.0 - 0.5 * i / steps) for i in range(steps + 1)], "leaf_grass", sides=3, sprite="culm", col=REED_CANE)
            turn = rnd.uniform(0, TAU)
            y = h * rnd.uniform(0.2, 0.3)
            gap = (1.0, 1.7, 2.6)[lod]
            while y < h * 0.94:
                f = y / h
                i = min(int(f * steps), steps - 1)
                at = pts[i] + (pts[i + 1] - pts[i]) * (f * steps - i)
                t = norm(pts[i + 1] - pts[i])
                away = heading(turn)
                e = rnd.uniform(0.5, 0.95)
                ld = norm(t * math.cos(e) + away * math.sin(e))
                dead = f < 0.36 and rnd.random() < 0.6
                c = pl.leaf_tint(rnd, 1.0, spread=0.1)
                col = REED_DEAD if dead else (c[0] * REED_LEAF[0], c[1] * REED_LEAF[1], c[2] * REED_LEAF[2])
                up = norm(np.cross(np.cross(ld, UP), ld))
                blade(m, rnd.choice(sprays.BLADES), at, ld, up, rnd.uniform(0.45, 0.75) * (1.0 - 0.3 * f) * (1.0, 1.15, 1.3)[lod], segs=3 if lod == 0 else 2, cols=1,
                      droop=rnd.uniform(0.5, 1.2) + (0.7 if dead else 0.0), fold=rnd.uniform(0.0, 0.25), twist=rnd.uniform(-0.8, 0.8),
                      width_scale=1.5 * (1.0, 1.2, 1.5)[lod], col=col)
                turn, y = turn + math.pi + rnd.uniform(-0.5, 0.5), y + rnd.uniform(0.16, 0.26) * gap
            if rnd.random() < 0.7:
                side = pl.side_of(top)
                nod = norm(top + out * 0.35 - UP * 0.15)
                for q in range(2 if lod == 0 else 1):
                    blade(m, rnd.choice(("reed_plume_a", "reed_plume_b")), pts[-1] - top * 0.03, nod, rot(side, top, math.pi / 2 * q + rnd.uniform(0, 1.0)),
                          rnd.uniform(0.3, 0.44), segs=2, cols=1, droop=0.25, fold=0.0)
            m.lod = saved


@species("jackalberry", "Diospyros mespiliformis", "large tree",
         "The jackalberry, the big tree of an island's edge and of every old termite mound: a dark, gnarled trunk "
         "and a dense, dark evergreen crown. Built from a scanned tree.", seeds=(1, 2, 3))
def jackalberry(m, rnd):
    model, scale, bark, turn = (("island_tree_01", 2.7, "scan_bark_a", 0.0), ("island_tree_02", 3.3, "scan_bark_b", 1.2),
                                ("island_tree_01", 2.3, "scan_bark_a", 2.6))[(SEED - 1) % 3]
    scans.tree(m, rnd, model, scale=scale, bark=bark, sink=0.12 * scale, tint=(0.6, 0.74, 0.62), dead=0.03, turn=turn)


@species("water_berry", "Syzygium cordatum", "large tree",
         "The water berry of the island fringe: a short, leaning trunk and a wide low crown of blue-green leaves "
         "that reaches out over the water. Built from a scanned tree.", seeds=(1, 2))
def water_berry(m, rnd):
    model, scale, bark, turn = (("island_tree_02", 2.5, "scan_bark_b", 0.0), ("island_tree_01", 1.8, "scan_bark_a", 4.0))[(SEED - 1) % 2]
    scans.tree(m, rnd, model, scale=scale, bark=bark, sink=0.12 * scale, tint=(0.72, 0.9, 0.8), dead=0.02, turn=turn, squash=0.9)


@species("water_fig", "Ficus verruculosa", "shrub",
         "The water fig: a dense dark shrub of leathery leaves on twisted stems, standing in the shallows along "
         "channels and lagoons. A scanned tree, small and sunk to its fork.", seeds=(1, 2, 3))
def water_fig(m, rnd):
    k = (SEED - 1) % 3
    scans.tree(m, rnd, ("island_tree_02", "island_tree_01", "island_tree_02")[k], scale=(0.85, 0.62, 0.7)[k], bark=("scan_bark_b", "scan_bark_a", "scan_bark_b")[k],
               sink=(0.45, 0.5, 0.35)[k], tint=(0.62, 0.8, 0.6), turn=(0.5, 3.0, 4.4)[k], layers=1, full=1.7, twigs=(70, 20, 0), coarse=1,
               keep=(1.0, 0.5, 0.3), grow=(1.0, 1.3, 1.8))


@species("drowned_tree", "a tree killed by the flood", "large tree",
         "A tree that the water reached and killed: a bleached grey trunk and its bare limbs and twigs standing in "
         "the flood. A scanned tree without its leaves.", seeds=(1, 2, 3))
def drowned_tree(m, rnd):
    k = (SEED - 1) % 3
    model, bark = (("island_tree_01", "scan_bone_a"), ("island_tree_02", "scan_bone_b"), ("island_tree_01", "scan_bone_a"))[k]
    scans.tree(m, rnd, model, scale=(1.9, 2.0, 1.5)[k], bark=bark, twig="scan_bone_twig", sink=0.25, leaves=False, twigs=(420, 110, 0),
               turn=(0.0, 1.0, 4.0)[k])


# ---------------------------------------------------------------------------------------------- commands

def _load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


#: what a felled scanned tree's stump is wrapped in (a scan's bark is unwrapped for its own trunk only)
STUMP_BARK = {"scan_bark_a": "bark_dark", "scan_bark_b": "bark_dark"}
#: scanned wood group -> the size (px) its albedo, and its normal map, go into the game at
SCAN_SIZE = {"scan_bark_a": (4096, 2048), "scan_bark_b": (4096, 2048), "scan_twig": (1024, 1024), "scan_bone_a": (2048, 2048),
             "scan_bone_b": (2048, 2048), "scan_bone_twig": (1024, 1024)}


def _scan_names(group):
    """(albedo, normal, orm) texture names of a scanned wood group: a bleached one shares its bark's relief."""
    model, prefix, res, bleached = SCAN_WOOD[group]
    return f"swamp_{group}_albedo.jpg", f"swamp_{model}_{prefix}normal.jpg", f"swamp_{model}_{prefix}orm.jpg"


def exporter():
    """The savanna's exporter, writing this set: with the scanned trees' own bark photographs."""
    from PIL import Image
    Image.MAX_IMAGE_PIXELS = None
    sx = _load("savanna_export", os.path.join(SAVANNA, "export.py"))
    jx = sx.jx
    jx.LEAF_THROUGH.update({"leaf": (0.35, (0.95, 1.0, 0.55)), "palm": (0.45, (0.95, 1.0, 0.55)), "grass": (0.4, (0.8, 1.0, 0.55)),
                            "reeds": (0.5, (0.9, 1.0, 0.55)), "papyrus": (0.35, (0.75, 1.0, 0.55)), "crown": (0.4, (0.95, 1.0, 0.55))})
    jx.NO_STUMP |= {"wild_date_palm", "fan_palm_young", "water_fig", "drowned_tree", "papyrus_clump", "bulrush_clump", "reed_stand", "lily_patch"}
    sx.GRASS_TEXTURES.clear()
    sx.GRASS_TEXTURES.update({"grass": "swamp_grass_tufts.png", "reeds": "swamp_grass_reeds.png", "papyrus": "swamp_grass_papyrus.png"})
    plain_textures, plain_materials, plain_trunk = jx.write_textures, jx.write_materials, jx.trunk_mesh

    def split(groups):
        scan = {g for g in groups if g.startswith("scan_")}
        return scan, (set(groups) - scan) | {STUMP_BARK[g] for g in scan if g in STUMP_BARK}

    def write_textures(assets, groups):
        scan, rest = split(groups)
        plain_textures(assets, rest)
        out = os.path.join(assets, "textures", "swamp")
        for group in sorted(scan):
            albedo, normal, arm = scan_maps(group)
            names = _scan_names(group)
            size, relief = SCAN_SIZE[group]
            for src, name, px, quality in ((albedo, names[0], size, 88), (normal, names[1], relief, 88), (arm, names[2], min(relief, 2048), 84)):
                path = os.path.join(out, name)
                if not os.path.exists(path):
                    im = Image.open(src).convert("RGB")
                    (im if im.width <= px else im.resize((px, px), Image.LANCZOS)).save(path, quality=quality, subsampling=0 if "normal" in name else 2,
                                                                                         optimize=True)

    def write_materials(assets, groups):
        scan, rest = split(groups)
        plain_materials(assets, rest)
        for group in sorted(scan):
            albedo, normal, orm = ("textures/swamp/" + n for n in _scan_names(group))
            data = {"version": 1, "mode": "Opaque", "albedo": albedo, "normal": normal, "metallicRoughness": orm, "occlusion": orm,
                    "baseColor": list(SCAN_TINT.get(group, (1.0, 1.0, 1.0))) + [1.0], "roughness": 1.0, "metallic": 0.0, "normalStrength": 1.0,
                    "vertexColorWeight": 1.0}
            with open(os.path.join(assets, "materials", "swamp", f"swamp_{group}.material"), "w") as f:
                json.dump(data, f, indent=2)
                f.write("\n")

    def trunk_mesh(trunk, height, sides, cut=False):
        return plain_trunk((trunk[0], STUMP_BARK.get(trunk[1], trunk[1]), trunk[2]), height, sides, cut)

    # A grass tuft's cards and a whole plant can be cut from the same atlas (papyrus, lilies), but not with the same
    # material: the tuft's is the grass shader's, colour only. The tufts' materials are named apart.
    plain_grass = sx.export_grass

    def export_grass(name, assets, *args, **kwargs):
        out = plain_grass(name, assets, *args, **kwargs)
        path = os.path.join(assets, "models", "swamp", f"grass_{name}.gltf")
        with open(path) as f:
            doc = json.load(f)
        for mat in doc["materials"]:
            mat["name"] = mat["name"].replace("swamp_leaf_", "swamp_tuft_")
            mat["extras"]["material"] = mat["extras"]["material"].replace("swamp_leaf_", "swamp_tuft_")
        with open(path, "w") as f:
            json.dump(doc, f, indent=1)
        return out

    def write_grass_material(assets):
        folder = os.path.join(assets, "materials", "swamp")
        os.makedirs(folder, exist_ok=True)
        mats = {f"swamp_tuft_{atlas}": {"version": 1, "mode": "Cutout", "albedo": f"textures/swamp/{texture}", "alphaCutoff": 0.5,
                                        "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0, "vertexColorWeight": 1.0}
                for atlas, texture in sx.GRASS_TEXTURES.items()}
        mats[f"swamp_{grasses.FAR}"] = {"version": 1, "mode": "Opaque", "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0,
                                        "vertexColorWeight": 1.0}
        for name, data in mats.items():
            with open(os.path.join(folder, f"{name}.material"), "w") as f:
                json.dump(data, f, indent=2)
                f.write("\n")

    jx.write_textures, jx.write_materials, jx.trunk_mesh = write_textures, write_materials, trunk_mesh
    sx.export_grass, sx.write_grass_material = export_grass, write_grass_material
    return sx


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    command = argv.pop(0) if argv else "help"
    if command == "atlas":
        only = argv[argv.index("--only") + 1].split(",") if "--only" in argv else None
        lv.build(None, "--sheet" in argv, only)
    elif command == "bake":
        import bake
        bake.SUBJECTS = fitted(SUBJECTS)
        bake.main(argv)
    elif command == "shots":
        shots = _load("savanna_shots", os.path.join(SAVANNA, "shots.py"))
        shots.main(argv + ([] if "--out" in argv else ["--out", os.path.join(HERE, ".cache", "renders")]))
    elif command == "export":
        names = [a for a in argv if not a.startswith("--")] or list(pl.SPECIES) + list(grasses.GRASSES)
        exporter().main(names + [a for a in argv if a.startswith("--")])
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
