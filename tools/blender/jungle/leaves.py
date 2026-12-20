#!/usr/bin/env python3
"""Leaf atlases for the jungle plants, cut from Poly Haven leaf scans (CC0).

    python3 leaves.py [--out DIR] [--sheet]

Every leaf the plants use is a *sprite*: one scanned leaf, cut out of its source atlas, turned upright
(the end that joins the stalk at the bottom, the tip at the top) and packed into a game atlas with its
normal map and its occlusion / roughness map. The atlases are what the plant meshes of ``plants.py`` are
mapped to, in Blender and later in the engine:

    <out>/jungle_<atlas>_albedo.png     colour + alpha (colour bled past the leaf edges, so mips do not halo)
    <out>/jungle_<atlas>_normal.png     tangent-space normals, OpenGL (+Y up), turned with the sprite
    <out>/jungle_<atlas>_orm.png        R = occlusion, G = roughness, B = metallic (0): the glTF layout
    <out>/jungle_atlases.json           for every sprite: atlas, uv rectangle, where the stalk joins, aspect

``ATLASES`` lists the sprites. Adding one: a name, the source scan, its rectangle in the scan (pixels of
the 2k map, x0 y0 x1 y1), which side the stalk is on, and the cell it gets in the atlas. ``--sheet`` writes
``<out>/jungle_<atlas>_sheet.jpg`` with every sprite outlined and named, to check the cut-outs by eye.

Needs numpy and Pillow, and the scans in the Poly Haven cache
(``python3 ../homestead/fetch_assets.py --manifest assets.json``). Default output: ``.cache/textures``.
"""
import argparse
import json
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(HERE, "..", "homestead", ".cache", "polyhaven", "models")
#: the plant set being built: the prefix of its texture files and of its index. Another set (the savanna:
#: ``../savanna/atlas.py``) changes this, the two folders below, ``SOURCES``, ``PROCEDURAL`` and ``ATLASES``.
SET = "jungle"
DEFAULT_OUT = os.path.join(HERE, ".cache", "textures")
BAKES = os.path.join(HERE, ".cache", "bakes")

#: key -> (Poly Haven model id, texture file stem, has an ARM map (else a roughness map only)[, the colour
#: map's name, "diff" unless given: some scans have a second one, such as "dry_diff"])
SOURCES = {
    "calathea": ("calathea_orbifolia_01", "calathea_orbifolia_01", True),
    "anthurium": ("anthurium_botany_01", "anthurium_botany_01", True),
    "fern": ("fern_02", "fern_02", True),
    "pachira": ("pachira_aquatica_01", "pachira_aquatica_01_leaves", True),
    "arrow": ("potted_plant_02", "potted_plant_02_leaves", False),
    "island": ("island_tree_01", "island_tree_01_leaves", True),
    "weed": ("weed_plant_02", "weed_plant_02", True),
}


def sprite(name, src, rect, base="b", cell=(256, 512), pivot=0.0, hub=None, exclude=(), seed=None, soften=0.0,
           tint=(1.0, 1.0, 1.0), open_px=0, whole=False):
    """One leaf to cut out.

    rect: x0, y0, x1, y1 in the source's 2k pixels. base: the side of ``rect`` the stalk is on ('b', 't',
    'l', 'r'); the sprite is turned so that side is down. cell: its size in the atlas, pixels. pivot: how
    far up the cell the stalk joins the blade (0 = the bottom edge; an arrow-shaped leaf joins at its notch).
    hub: for a palmate leaf, where the leaflets meet, in source pixels. exclude: rectangles of the source
    to blank first (neighbours that touch the leaf). seed: a source pixel inside the leaf, when the middle
    of ``rect`` is not. soften: 0..1, how much of the scan's light/dark striping to take out. tint: colour
    multiplier. open_px: drops whatever hangs on the leaf by a neck thinner than twice this many source
    pixels (scan debris; it also takes a stalk off, and that much of a thin tip). whole: keep every opaque
    pixel of ``rect`` (a baked spray is many separate leaves); ``rect=None`` is the whole picture.
    """
    return dict(name=name, src=src, rect=rect, base=base, cell=cell, pivot=pivot, hub=hub, exclude=exclude, seed=seed,
                soften=soften, tint=tint, open_px=open_px, whole=whole)


# ------------------------------------------------------------------------------------- drawn sources


def _noise(shape, cells, rng):
    """Smooth noise 0..1 of ``shape`` (rows, columns) from a coarse random grid of ``cells``."""
    low = (rng.random(cells) * 255).astype(np.uint8)
    return np.asarray(Image.fromarray(low).resize((shape[1], shape[0]), Image.BICUBIC), dtype=np.float32) / 255.0


def _normal_from_height(height, strength):
    """Tangent-space normal map (OpenGL) of a height field; image rows run down."""
    dy, dx = np.gradient(height)
    n = np.dstack([-dx * strength, dy * strength, np.ones_like(height)])
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return (n * 0.5 + 0.5).astype(np.float32)


def _grid(w, h):
    """x in -1..1 across and t in 0..1 from the bottom (stalk) to the top (tip), as (h, w) arrays."""
    x = np.linspace(-1.0, 1.0, w, dtype=np.float32)[None, :].repeat(h, axis=0)
    t = np.linspace(1.0, 0.0, h, dtype=np.float32)[:, None].repeat(w, axis=1)
    return x, t


def draw_leaflet(seed=1, w=96, h=1024):
    """A palm leaflet: a long pleated blade with a pale midrib and fine veins along it."""
    rng = np.random.default_rng(seed)
    x, t = _grid(w, h)
    width = np.where(t < 0.2, 0.35 + 0.65 * (t / 0.2) ** 0.7, (1.0 - np.clip((t - 0.2) / 0.8, 0, 1) ** 1.7) ** 0.85) * 0.92
    alpha = np.clip((width - np.abs(x)) * w * 0.5, 0, 1)
    streak = _noise((h, w), (6, 40), rng)
    patch = _noise((h, w), (9, 3), rng)
    green = np.array([0.20, 0.36, 0.13], np.float32)
    colour = green[None, None, :] * (0.78 + 0.3 * streak[..., None] + 0.14 * patch[..., None])
    rib = np.exp(-(x / 0.07) ** 2)[..., None]
    colour = colour * (1 - 0.75 * rib) + np.array([0.52, 0.56, 0.26], np.float32) * 0.75 * rib
    tip = np.clip((t - 0.86) / 0.14, 0, 1)[..., None] * (0.4 + 0.6 * patch[..., None])
    colour = colour * (1 - tip) + np.array([0.50, 0.42, 0.20], np.float32) * tip
    edge = np.clip(np.abs(x) / np.maximum(width, 1e-3), 0, 1)[..., None]
    colour *= 1.0 - 0.18 * edge ** 3
    height = (1.0 - np.abs(x) / np.maximum(width, 0.05)) * 6.0 + np.sin(x * 46.0) * 0.25  # folded like a roof, ribbed
    normal = _normal_from_height(height, 0.35)
    orm = np.dstack([np.ones_like(x), 0.40 + 0.12 * streak, np.zeros_like(x)])
    return np.clip(colour, 0, 1), alpha, normal, orm.astype(np.float32)


def draw_stalk(seed=1, w=48, h=512):
    """A palm leaf stalk: yellow-green, browner and fibrous towards the base."""
    rng = np.random.default_rng(seed)
    x, t = _grid(w, h)
    fibre = _noise((h, w), (4, 30), rng)
    base = np.clip(1.0 - t / 0.5, 0, 1)[..., None]
    colour = (np.array([0.40, 0.44, 0.18], np.float32) * (1 - base) + np.array([0.33, 0.26, 0.14], np.float32) * base) * (0.8 + 0.4 * fibre[..., None])
    normal = _normal_from_height(fibre * 2.0, 0.6)
    orm = np.dstack([np.ones_like(x), 0.55 + 0.2 * fibre, np.zeros_like(x)])
    return np.clip(colour, 0, 1), np.ones_like(x), normal, orm.astype(np.float32)


def draw_banana(seed=1, w=420, h=1500):
    """A wild banana leaf: a long paddle with a thick pale midrib, close side veins, and wind tears along them."""
    rng = np.random.default_rng(seed)
    x, t = _grid(w, h)
    rise = np.clip(t / 0.10, 0, 1) ** 0.6
    fall = np.sqrt(np.clip(1.0 - (np.clip((t - 0.72) / 0.28, 0, 1)) ** 2, 0, 1))
    wobble = _noise((h, 2), (40, 2), rng)  # each margin wanders on its own
    margin = np.where(x < 0, wobble[:, :1], wobble[:, 1:])
    width = rise * fall * (0.90 + 0.08 * margin)
    ax = np.abs(x)
    s = t - ax * 0.085  # a side vein runs out and a little forward: constant s along it
    alpha = np.clip((width - ax) * w * 0.5, 0, 1)
    tears = np.zeros_like(x)
    for side in (-1, 1):
        for _ in range(int(rng.integers(7, 13))):
            s0 = rng.uniform(0.12, 0.93)
            start = rng.uniform(0.15, 0.85)      # how far out from the midrib the tear begins
            gape = rng.uniform(0.004, 0.016)
            rel = ax / np.maximum(width, 1e-3)
            open_ = gape * np.clip((rel - start) / (1.0 - start), 0, 1) ** 0.8
            hit = (np.abs(s - s0) < open_) & (np.sign(x) == side) & (rel > start)
            tears = np.maximum(tears, hit.astype(np.float32))
    alpha = alpha * (1.0 - tears)
    big = _noise((h, w), (7, 4), rng)
    fine = _noise((h, w), (300, 6), rng)
    vein = 0.5 + 0.5 * np.sin(s * 2 * np.pi * 190.0)
    green = np.array([0.24, 0.43, 0.12], np.float32)
    colour = green[None, None, :] * (0.80 + 0.22 * big[..., None] + 0.10 * fine[..., None] + 0.07 * vein[..., None])
    colour += np.array([0.10, 0.08, -0.01], np.float32) * np.clip(ax / np.maximum(width, 1e-3) - 0.55, 0, 1)[..., None]  # yellower rim
    ribw = 0.045 * (1.0 - 0.75 * t)
    rib = np.exp(-(x / ribw) ** 2)[..., None]
    colour = colour * (1 - rib) + np.array([0.62, 0.66, 0.36], np.float32) * rib
    a8 = Image.fromarray((alpha * 255).astype(np.uint8))
    near_edge = np.clip(1.0 - np.asarray(a8.filter(ImageFilter.GaussianBlur(5)), dtype=np.float32) / 255.0, 0, 1) * 2.2
    brown = np.clip(near_edge * (0.5 + 0.9 * big), 0, 1)[..., None] * 0.85
    colour = colour * (1 - brown) + np.array([0.42, 0.30, 0.13], np.float32) * brown
    height = vein * 0.6 + (1.0 - rib[..., 0]) * 0.0 - rib[..., 0] * 2.5 + big * 1.5
    normal = _normal_from_height(height, 0.7)
    orm = np.dstack([1.0 - 0.3 * rib[..., 0], 0.36 + 0.12 * fine + 0.25 * brown[..., 0], np.zeros_like(x)])
    return np.clip(colour, 0, 1), alpha, normal, orm.astype(np.float32)


#: name -> painter() returning colour, alpha, normal, orm
PROCEDURAL = {
    "leaflet": lambda: draw_leaflet(1),
    "stalk": lambda: draw_stalk(1),
    "banana_a": lambda: draw_banana(1),
    "banana_b": lambda: draw_banana(2),
}


ATLASES = {
    # Forest-floor plants: big single leaves on stalks.
    "understory": dict(size=2048, sprites=[
        sprite("maranta_a", "calathea", (89, 47, 861, 939), cell=(440, 510), pivot=0.07, soften=0.85, tint=(0.8, 0.95, 0.7)),
        sprite("maranta_b", "calathea", (948, 34, 1796, 890), cell=(480, 486), pivot=0.02, soften=0.85, tint=(0.8, 0.95, 0.7)),
        sprite("stem_green", "calathea", (1822, 30, 1888, 1200), cell=(40, 510), seed=(1855, 600)),
        sprite("arrow_a", "arrow", (64, 21, 905, 1289), cell=(340, 510), pivot=0.37, open_px=18),
        sprite("arrow_b", "arrow", (880, 32, 1463, 980), cell=(300, 486), pivot=0.23, open_px=18),
        sprite("arrow_c", "arrow", (806, 926, 1855, 2048), cell=(456, 486), pivot=0.29, open_px=18, seed=(1200, 1500)),
        sprite("ginger_a", "anthurium", (984, 59, 2018, 481), base="l", cell=(216, 530)),
        sprite("ginger_b", "anthurium", (91, 1484, 1465, 1997), base="l", cell=(200, 530)),
        sprite("ginger_c", "anthurium", (1575, 852, 1959, 1946), cell=(190, 530)),
        sprite("fern_a", "fern", (180, 229, 477, 1942), cell=(130, 750)),
        sprite("fern_b", "fern", (640, 53, 929, 1560), cell=(140, 730)),
        sprite("fern_c", "fern", (1041, 57, 1344, 1020), cell=(160, 510)),
        sprite("broad_a", "weed", (490, 10, 1400, 600), base="r", cell=(300, 470), open_px=22),
        sprite("broad_b", "weed", (290, 990, 1390, 1610), base="r", cell=(280, 500), open_px=22),
        sprite("broad_c", "weed", (690, 1550, 1880, 2040), base="r", cell=(220, 520), open_px=22),
        sprite("broad_dead", "weed", (10, 240, 530, 1190), base="t", cell=(250, 470), open_px=22),
    ]),
    # Tree leaves: whole hand-shaped leaves and single elliptic leaves.
    "canopy": dict(size=2048, sprites=[
        sprite("palmate_a", "pachira", (85, 85, 937, 1096), cell=(500, 590), hub=(587, 772)),
        sprite("palmate_b", "pachira", (1001, 85, 1821, 926), cell=(500, 512), hub=(1520, 634)),
        sprite("palmate_c", "pachira", (45, 943, 952, 2012), cell=(500, 590), hub=(587, 1677)),
        sprite("palmate_d", "pachira", (1020, 933, 1853, 1832), cell=(480, 512), hub=(1575, 1519)),
        sprite("elliptic_a", "island", (337, 42, 687, 801), cell=(180, 390), tint=(0.74, 0.9, 0.8)),
        sprite("elliptic_b", "island", (740, 64, 984, 736), cell=(140, 384), tint=(0.62, 0.86, 0.8)),
        sprite("elliptic_c", "island", (1060, 100, 1327, 740), cell=(160, 384), tint=(0.7, 0.9, 0.8)),
        sprite("elliptic_d", "island", (1420, 42, 1668, 844), cell=(120, 390), tint=(0.58, 0.84, 0.7)),
        sprite("elliptic_e", "island", (443, 1181, 725, 2044), cell=(130, 390), tint=(0.6, 0.85, 0.75)),
        sprite("elliptic_f", "island", (865, 1236, 1150, 2044), cell=(140, 390), tint=(0.58, 0.84, 0.72)),
        # sprays of those leaves on a twig, rendered by bake.py: what a tree's crown is made of
        sprite("spray_broad_a", "bake:spray_broad_a", None, cell=(440, 520), whole=True),
        sprite("spray_broad_b", "bake:spray_broad_b", None, cell=(440, 520), whole=True),
        sprite("spray_broad_c", "bake:spray_broad_c", None, cell=(400, 400), whole=True),
        sprite("spray_kapok_a", "bake:spray_kapok_a", None, cell=(460, 460), whole=True),
        sprite("spray_kapok_b", "bake:spray_kapok_b", None, cell=(460, 460), whole=True),
    ]),
    # Palms and bananas: drawn leaflets and whole fronds rendered from them.
    "palm": dict(size=2048, sprites=[
        sprite("leaflet", "proc:leaflet", None, cell=(60, 520), whole=True),
        sprite("stalk", "proc:stalk", None, cell=(44, 520), whole=True),
        sprite("banana_a", "proc:banana_a", None, cell=(330, 1100), whole=True),
        sprite("banana_b", "proc:banana_b", None, cell=(330, 1100), whole=True),
        sprite("frond_oil_a", "bake:frond_oil_a", None, cell=(420, 1400), whole=True),
        sprite("frond_oil_b", "bake:frond_oil_b", None, cell=(420, 1400), whole=True),
        sprite("frond_raffia", "bake:frond_raffia", None, cell=(380, 1500), whole=True),
    ]),
}


def _load(src):
    """A source as float arrays (0..1): colour (sRGB-encoded), alpha, normal, orm.

    ``src`` is a key of :data:`SOURCES` (a scan), ``proc:<name>`` (drawn by :data:`PROCEDURAL`) or
    ``bake:<name>`` (rendered by bake.py into ``BAKES``; ``None`` is returned while it does not exist).
    """
    if src.startswith("proc:"):
        return PROCEDURAL[src[5:]]()
    if src.startswith("bake:"):
        base = os.path.join(BAKES, src[5:])
        if not os.path.exists(base + "_albedo.png"):
            return None
        rgba = np.asarray(Image.open(base + "_albedo.png").convert("RGBA"), dtype=np.float32) / 255.0
        normal = np.asarray(Image.open(base + "_normal.png").convert("RGB"), dtype=np.float32) / 255.0
        orm = np.asarray(Image.open(base + "_orm.png").convert("RGB"), dtype=np.float32) / 255.0
        return rgba[..., :3].copy(), rgba[..., 3].copy(), normal, orm
    model, stem, has_arm = SOURCES[src][:3]
    diff = SOURCES[src][3] if len(SOURCES[src]) > 3 else "diff"
    d = os.path.join(CACHE, model, "textures")

    def img(suffix, mode):
        for ext in ("jpg", "png"):
            p = os.path.join(d, f"{stem}_{suffix}_2k.{ext}")
            if os.path.exists(p):
                return np.asarray(Image.open(p).convert(mode), dtype=np.float32) / 255.0
        raise FileNotFoundError(f"{stem}_{suffix}_2k in {d}: run ../homestead/fetch_assets.py --manifest assets.json")

    colour = img(diff, "RGB")
    alpha = img("alpha", "L")
    normal = img("nor_gl", "RGB")
    if has_arm:
        orm = img("arm", "RGB")
        orm[..., 2] = 0.0
    else:
        rough = img("rough", "L")
        orm = np.stack([np.ones_like(rough), rough, np.zeros_like(rough)], axis=-1)
    return colour, alpha, normal, orm


def _connected(mask, seed):
    """The part of ``mask`` connected to ``seed`` (row, column)."""
    region = np.zeros_like(mask)
    if not mask[seed]:  # the nearest set pixel
        ys, xs = np.nonzero(mask)
        k = np.argmin((ys - seed[0]) ** 2 + (xs - seed[1]) ** 2)
        seed = (ys[k], xs[k])
    region[seed] = True
    while True:
        grown = region.copy()
        grown[1:] |= region[:-1]
        grown[:-1] |= region[1:]
        grown[:, 1:] |= region[:, :-1]
        grown[:, :-1] |= region[:, 1:]
        grown &= mask
        if grown.sum() == region.sum():
            return region
        region = grown


def _grow(mask, steps):
    """Dilates (steps > 0) or erodes (steps < 0) a mask, 8-connected."""
    m = mask if steps > 0 else ~mask
    for _ in range(abs(steps)):
        g = m.copy()
        g[1:] |= m[:-1]
        g[:-1] |= m[1:]
        g[:, 1:] |= g[:, :-1].copy()
        g[:, :-1] |= g[:, 1:].copy()
        m = g
    return m if steps > 0 else ~m


def _turn(a, base):
    """Turns a cut-out so that ``base`` is at the bottom. Returns the array and the quarter turns (CCW)."""
    k = {"b": 0, "r": 3, "t": 2, "l": 1}[base]
    return np.rot90(a, k), k


def _bleed(colour, alpha, steps=24):
    """Spreads the leaf's edge colour into the transparent surround."""
    out = colour.copy()
    known = alpha > 0.5
    for _ in range(steps):
        acc = np.zeros_like(out)
        cnt = np.zeros(known.shape, np.float32)
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            sh = np.roll(out, (dy, dx), axis=(0, 1))
            k = np.roll(known, (dy, dx), axis=(0, 1))
            acc += sh * k[..., None]
            cnt += k
        new = (~known) & (cnt > 0)
        out[new] = acc[new] / cnt[new][..., None]
        known = known | new
    out[~known] = out[known].mean(axis=0) if known.any() else 0.0
    return out


def cut(sp, sources):
    """Cuts one sprite: colour, alpha, normal, orm arrays of its cell size, and its record."""
    colour, alpha, normal, orm = sources[sp["src"]]
    alpha = alpha.copy()
    for (x0, y0, x1, y1) in sp["exclude"]:
        alpha[y0:y1, x0:x1] = 0.0
    x0, y0, x1, y1 = sp["rect"] or (0, 0, alpha.shape[1], alpha.shape[0])
    a = alpha[y0:y1, x0:x1]
    seed = sp["seed"] or ((x0 + x1) // 2, (y0 + y1) // 2)
    seed = sp["hub"] or seed
    mask = a > 0.4
    seed = (seed[1] - y0, seed[0] - x0)
    if sp["whole"]:
        region = mask
    elif sp["open_px"]:
        core = _connected(_grow(mask, -sp["open_px"]), seed)
        region = _grow(core, sp["open_px"] + 4) & mask
    else:
        region = _connected(mask, seed)
    a = a * region if not sp["whole"] else a
    c = colour[y0:y1, x0:x1].copy()
    n = normal[y0:y1, x0:x1].copy()
    o = orm[y0:y1, x0:x1].copy()
    # Trim to the leaf.
    ys, xs = np.nonzero(region)
    ty0, ty1, tx0, tx1 = ys.min(), ys.max() + 1, xs.min(), xs.max() + 1
    a, c, n, o = a[ty0:ty1, tx0:tx1], c[ty0:ty1, tx0:tx1], n[ty0:ty1, tx0:tx1], o[ty0:ty1, tx0:tx1]
    hub = None
    if sp["hub"]:
        hub = np.array([sp["hub"][0] - x0 - tx0, sp["hub"][1] - y0 - ty0], dtype=np.float64)  # x, y in the trimmed cut
    h0, w0 = a.shape
    a, k = _turn(a, sp["base"])
    c, _ = _turn(c, sp["base"])
    n, _ = _turn(n, sp["base"])
    o, _ = _turn(o, sp["base"])
    if k:  # the normals' x, y turn with the picture (x right, y up in the image; rot90 is counter-clockwise)
        v = n[..., :2] * 2.0 - 1.0
        ang = k * np.pi / 2
        cs, sn = np.cos(ang), np.sin(ang)
        vx = cs * v[..., 0] - sn * v[..., 1]
        vy = sn * v[..., 0] + cs * v[..., 1]
        n = n.copy()
        n[..., 0] = vx * 0.5 + 0.5
        n[..., 1] = vy * 0.5 + 0.5
    if sp["soften"] > 0.0:  # take the scan's ornamental striping down: keep the hue, flatten the lightness
        lum = c.mean(axis=-1, keepdims=True)
        blur = np.asarray(Image.fromarray((np.clip(lum[..., 0], 0, 1) * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(28)),
                          dtype=np.float32)[..., None] / 255.0
        target = c * (blur / np.maximum(lum, 1e-3))
        dark = np.minimum(c, target) * 0.5 + target * 0.5      # the pale bands go down to the green beside them
        c = c * (1 - sp["soften"]) + dark * sp["soften"]
    c = np.clip(c * np.array(sp["tint"], dtype=np.float32), 0, 1)
    cw, ch = sp["cell"]
    pad = 6

    def fit(arr, mode, resample=Image.LANCZOS):
        im = Image.fromarray((np.clip(arr, 0, 1) * 255).astype(np.uint8), mode)
        return np.asarray(im.resize((cw - 2 * pad, ch - 2 * pad), resample), dtype=np.float32) / 255.0

    c = _bleed(c, a)
    n = _bleed(n, a)
    o = _bleed(o, a)
    out = {}
    for key, arr, mode in (("colour", c, "RGB"), ("alpha", a, "L"), ("normal", n, "RGB"), ("orm", o, "RGB")):
        f = fit(arr, mode)
        full = np.zeros((ch, cw) + f.shape[2:], np.float32)
        if key != "alpha":  # the bled colour carries on into the padding
            full[...] = f.reshape(-1, f.shape[-1]).mean(axis=0)
            full[pad:-pad, pad:-pad] = f
            full = _edge_pad(full, pad)
        else:
            full[pad:-pad, pad:-pad] = f
        out[key] = full
    rec = dict(aspect=(a.shape[1] / a.shape[0]), pivot=sp["pivot"])
    if hub is not None:  # the hub in the turned cut, as fractions from the left and the bottom
        hx, hy = hub
        if sp["base"] != "b":
            raise ValueError("a palmate sprite is cut upright")
        rec["hub"] = [float(hx / w0), float(1.0 - hy / h0)]
    return out, rec


def _edge_pad(full, pad):
    full[:pad] = full[pad:pad + 1]
    full[-pad:] = full[-pad - 1:-pad]
    full[:, :pad] = full[:, pad:pad + 1]
    full[:, -pad:] = full[:, -pad - 1:-pad]
    return full


def pack(cells, size):
    """Shelf packing, tallest first. cells: [(name, w, h)] -> {name: (x, y)}."""
    order = sorted(cells, key=lambda c: -c[2])
    x = y = shelf = 0
    at = {}
    for name, w, h in order:
        if x + w > size:
            x, y, shelf = 0, y + shelf, 0
        if y + h > size:
            raise ValueError(f"atlas of {size} px is full at '{name}'")
        at[name] = (x, y)
        x += w
        shelf = max(shelf, h)
    return at


def build(out_dir=None, sheet=False, only=None):
    """Writes every atlas (or ``only``) and <set>_atlases.json. Returns the sprite records."""
    out_dir = out_dir or DEFAULT_OUT
    os.makedirs(out_dir, exist_ok=True)
    sources = {}
    index_path = os.path.join(out_dir, f"{SET}_atlases.json")
    index = json.load(open(index_path)) if os.path.exists(index_path) else {}
    for atlas, spec in ATLASES.items():
        if only and atlas not in only:
            continue
        size = spec["size"]
        for sp in spec["sprites"]:
            if sp["src"] not in sources:
                sources[sp["src"]] = _load(sp["src"])
        have = [sp for sp in spec["sprites"] if sources[sp["src"]] is not None]
        for sp in spec["sprites"]:
            if sources[sp["src"]] is None:
                print(f"  {sp['name']}: not baked yet (python3 bake.py), left out")
        spec = dict(spec, sprites=have)
        cuts = {sp["name"]: cut(sp, sources) for sp in spec["sprites"]}
        at = pack([(sp["name"], sp["cell"][0], sp["cell"][1]) for sp in spec["sprites"]], size)
        colour = np.zeros((size, size, 3), np.float32)
        alpha = np.zeros((size, size), np.float32)
        normal = np.zeros((size, size, 3), np.float32)
        normal[...] = (0.5, 0.5, 1.0)
        orm = np.zeros((size, size, 3), np.float32)
        orm[...] = (1.0, 0.6, 0.0)
        mean = np.zeros(3)
        for sp in spec["sprites"]:
            (maps, rec), (x, y) = cuts[sp["name"]], at[sp["name"]]
            w, h = sp["cell"]
            colour[y:y + h, x:x + w] = maps["colour"]
            alpha[y:y + h, x:x + w] = maps["alpha"]
            normal[y:y + h, x:x + w] = maps["normal"]
            orm[y:y + h, x:x + w] = maps["orm"]
            mean += maps["colour"].reshape(-1, 3).mean(axis=0)
            pad = 6  # uv rectangle of the leaf itself: u0, v0 (bottom left), u1, v1 (top right), v up
            rec.update(atlas=atlas, uv=[(x + pad) / size, 1.0 - (y + h - pad) / size, (x + w - pad) / size, 1.0 - (y + pad) / size])
            index[sp["name"]] = rec
        empty = alpha == 0
        unused = np.ones((size, size), bool)
        for sp in spec["sprites"]:
            x, y = at[sp["name"]]
            unused[y:y + sp["cell"][1], x:x + sp["cell"][0]] = False
        colour[unused] = mean / len(spec["sprites"])
        del empty
        rgba = np.dstack([colour, alpha])
        Image.fromarray((np.clip(rgba, 0, 1) * 255).astype(np.uint8), "RGBA").save(os.path.join(out_dir, f"{SET}_{atlas}_albedo.png"))
        Image.fromarray((np.clip(normal, 0, 1) * 255).astype(np.uint8), "RGB").save(os.path.join(out_dir, f"{SET}_{atlas}_normal.png"))
        Image.fromarray((np.clip(orm, 0, 1) * 255).astype(np.uint8), "RGB").save(os.path.join(out_dir, f"{SET}_{atlas}_orm.png"))
        used = 1.0 - unused.mean()
        print(f"{atlas}: {len(spec['sprites'])} sprites, {size} px, {used * 100:.0f} % used")
        if sheet:
            show = colour * (0.25 + 0.75 * alpha[..., None])
            im = Image.fromarray((np.clip(show, 0, 1) * 255).astype(np.uint8), "RGB")
            dr = ImageDraw.Draw(im)
            for sp in spec["sprites"]:
                x, y = at[sp["name"]]
                w, h = sp["cell"]
                dr.rectangle([x, y, x + w - 1, y + h - 1], outline=(255, 255, 0))
                dr.text((x + 4, y + 3), sp["name"], fill=(255, 255, 255))
                rec = index[sp["name"]]
                py = y + h - 6 - rec["pivot"] * (h - 12)
                dr.line([x, py, x + w, py], fill=(255, 0, 0))
                if "hub" in rec:
                    hx, hy = x + 6 + rec["hub"][0] * (w - 12), y + h - 6 - rec["hub"][1] * (h - 12)
                    dr.ellipse([hx - 6, hy - 6, hx + 6, hy + 6], outline=(255, 0, 0), width=2)
            im.save(os.path.join(out_dir, f"{SET}_{atlas}_sheet.jpg"), quality=88)
    json.dump(index, open(index_path, "w"), indent=1, sort_keys=True)
    return index


def load_index(out_dir=None):
    """The sprite records of <set>_atlases.json (building the atlases first when they are missing)."""
    out_dir = out_dir or DEFAULT_OUT
    path = os.path.join(out_dir, f"{SET}_atlases.json")
    if not os.path.exists(path):
        return build(out_dir)
    return json.load(open(path))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=None)
    ap.add_argument("--sheet", action="store_true", help="also write an outlined sheet per atlas")
    ap.add_argument("--only", default=None, help="comma list of atlases")
    args = ap.parse_args()
    build(args.out, args.sheet, args.only.split(",") if args.only else None)
