#!/usr/bin/env python3
"""Lays the leaves of the jungle's three atlases into the one shared atlas the game uses (numpy and Pillow).

    python3 pack.py                     # from .cache/textures, where leaves.py and bake.py leave the three atlases
    python3 pack.py --from DIR          # from a folder with jungle_<atlas>_albedo.png, _normal and _orm (png or jpg)

``leaves.py`` cuts every leaf at the size it is shown at and packs the cuts as rectangles, the leaves that only
the sprays are baked from among them. This takes the sprites the plants are mapped to (``SPRITES``) and lays
them as shapes: a card only shows what is inside its outline (``cards.py``), so what has to stay clear of other
leaves is the outlines the plants' levels of detail really use, not the leaf's rectangle. Pixels are copied, not
resampled, so every leaf keeps its texel density; a leaf can be turned by quarter turns, its normals with it.

Writes ``.cache/textures/jungle_leaves_albedo.png``, ``_normal.png``, ``_orm.png`` (``export.py`` puts them in
the game) and ``sprites.json`` beside this script, which ``plants.py`` builds from. ``sprites.json`` is committed:
it also keeps each leaf's proportions, so plants can be exported without the scans.
"""
import argparse
import concurrent.futures
import json
import os
import random
import sys

import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import cards  # noqa: E402
import leaves as lv  # noqa: E402
import plants  # noqa: E402

#: the shared atlas, pixels. Every sprite fits at the size leaves.py cuts it at.
WIDTH, HEIGHT = 3584, 2048
#: leaf group (a material of its own, see ``plants.atlas_of``; also the atlas of ``leaves.py`` they come from) -> its sprites
SPRITES = {
    "canopy": ("palmate_a", "palmate_b", "palmate_c", "palmate_d", "spray_broad_a", "spray_broad_b", "spray_broad_c",
               "spray_kapok_a", "spray_kapok_b"),
    "understory": ("maranta_a", "maranta_b", "stem_green", "arrow_a", "arrow_b", "arrow_c", "ginger_a", "ginger_b", "ginger_c",
                   "fern_a", "fern_b", "fern_c", "broad_a", "broad_b", "broad_c", "broad_dead"),
    "palm": ("leaflet", "stalk", "banana_a", "banana_b", "frond_oil_a", "frond_oil_b", "frond_raffia"),
}
#: clear pixels kept round a leaf inside its card, so the card's edge doesn't cut the leaf in the first mip levels
MARGIN = 4
#: pixels between the cards of two leaves: no neighbour shows down to the mip level where this is one texel
GAP = 8
#: leaves are placed on this grid, pixels: a block of the game's texture compression belongs to one leaf
GRID = 4
#: room round a sprite for cards that reach outside its rectangle, pixels
BORDER = 96
PAD = 6     # leaves.cut's border inside a cell
MAPS = ("albedo", "normal", "orm")


def read_cells(folder):
    """Every sprite's pixels, cut from the three atlases in ``folder``: name -> {map: float array}, 0..255."""
    out = {}
    for atlas, spec in lv.ATLASES.items():
        sheets = {}
        for kind in MAPS:
            path = next((p for p in (os.path.join(folder, f"jungle_{atlas}_{kind}.{e}") for e in ("png", "jpg")) if os.path.exists(p)), None)
            if path is None:
                raise SystemExit(f"no jungle_{atlas}_{kind} in {folder}: run leaves.py and bake.py, or see README.md for packing without the scans")
            sheets[kind] = np.asarray(Image.open(path).convert("RGBA" if kind == "albedo" else "RGB"))
        at = lv.pack([(sp["name"], *sp["cell"]) for sp in spec["sprites"]], spec["size"])
        for sp in spec["sprites"]:
            (x, y), (w, h) = at[sp["name"]], sp["cell"]
            out[sp["name"]] = {kind: sheets[kind][y:y + h, x:x + w] for kind in MAPS}
    return out


def measure(alpha):
    """The profile and hull (see cards.py) of a sprite's alpha picture (0..255), as fractions of the leaf's rectangle."""
    solid = alpha >= 64
    h, w = alpha.shape
    iw, ih = w - 2 * PAD, h - 2 * PAD
    ys, xs = np.nonzero(solid)
    left, right = [None] * cards.PROFILE, [None] * cards.PROFILE
    for k in range(cards.PROFILE):
        top, low = h - PAD - (k + 1) / cards.PROFILE * ih - MARGIN, h - PAD - k / cards.PROFILE * ih + MARGIN
        on = (ys + 1 > top) & (ys < low)
        if on.any():
            left[k] = round(max(0.0, (xs[on].min() - MARGIN - PAD) / iw), 5)
            right[k] = round(min(1.0, (xs[on].max() + 1 + MARGIN - PAD) / iw), 5)
    edge = [(x + dx, y + dy) for x, y in zip(xs, ys) for dx, dy in ((0, 0), (1, 1))]
    r = MARGIN
    hull = cards.rim([((x - PAD) / 1.0, (h - PAD - y) / 1.0) for x, y in edge])
    # move every side of the hull out by the margin
    cx, cy = np.mean(hull, axis=0)
    grown = []
    for x, y in hull:
        d = np.array([x - cx, y - cy])
        grown.append(tuple(np.array([x, y]) + d / max(np.linalg.norm(d), 1e-6) * r * 1.1))
    return dict(profile=[left, right], hull=[[round(x / iw, 5), round(y / ih, 5)] for x, y in grown])


def _shapes(name):
    """The outlines one species uses at its three levels, over all its variants: sprite -> polygons."""
    cards.used.clear()
    cards._cache.clear()
    for seed in plants.SPECIES[name].seeds:
        for lod in range(3):
            plants.build_mesh(name, seed, lod)
    return {k: sorted(v) for k, v in cards.used.items()}


def _region(rec, polygons):
    """What a sprite needs clear: a mask of its cell with BORDER pixels round it (rows from the top)."""
    w, h = rec["cell"]
    im = Image.new("L", (w + 2 * BORDER, h + 2 * BORDER), 0)
    dr = ImageDraw.Draw(im)
    iw, ih = w - 2 * PAD, h - 2 * PAD
    if not polygons:    # a stalk's strip: all of it
        polygons = [((0, 0), (1, 0), (1, 1), (0, 1))]
    for poly in polygons:
        dr.polygon([(BORDER + PAD + a * iw, BORDER + h - PAD - b * ih) for a, b in poly], fill=255, outline=255)
    return np.asarray(im) > 0


def _grow(mask, steps):
    """``mask`` widened by ``steps`` pixels in every direction."""
    out = np.pad(mask, steps)
    for axis in (0, 1):
        total = np.cumsum(np.insert(out.astype(np.int32), 0, 0, axis=axis), axis=axis)
        n = out.shape[axis]
        lo, hi = np.clip(np.arange(n) - steps, 0, n), np.clip(np.arange(n) + steps + 1, 0, n)
        out = np.take(total, hi, axis=axis) - np.take(total, lo, axis=axis) > 0
    return out


def _coarse(mask):
    """``mask`` cut to what it holds and brought down to GRID: (blocks, offset x, offset y of the cut in ``mask``)."""
    ys, xs = np.nonzero(mask)
    x0, y0 = int(xs.min()), int(ys.min())
    m = mask[y0:ys.max() + 1, x0:xs.max() + 1]
    m = np.pad(m, ((0, -m.shape[0] % GRID), (0, -m.shape[1] % GRID)))
    return m.reshape(m.shape[0] // GRID, GRID, m.shape[1] // GRID, GRID).any(axis=(1, 3)), x0, y0


def _try(args):
    """One packing in a given order. Returns (blocks of height used, or None if it doesn't fit; name -> (turn, x, y))."""
    order, shapes, size, seed = args
    w, h = size
    rng = random.Random(seed)
    taken = np.zeros((h, w), np.float32)
    at, used_h = {}, 0
    for name in order:
        spectrum = np.fft.rfft2(taken)      # (a correlation: at the places where a shape is wholly inside, nothing wraps round)
        best = None
        for turn in shapes[name]:
            m, ox, oy = shapes[name][turn]
            mh, mw = m.shape
            if mh > h or mw > w:
                continue
            hits = np.fft.irfft2(spectrum * np.conj(np.fft.rfft2(m.astype(np.float32), (h, w))), (h, w))[:h - mh + 1, :w - mw + 1]
            ys, xs = np.nonzero(hits < 0.5)
            if not len(ys):
                continue
            score = (ys + mh) * 1.0 + 0.35 * ys + 0.02 * xs + rng.uniform(0, 4)
            k = int(score.argmin())
            if best is None or score[k] < best[0]:
                best = (float(score[k]), turn, int(xs[k]), int(ys[k]), m)
        if best is None:
            return None, name
        _, turn, x, y, m = best
        taken[y:y + m.shape[0], x:x + m.shape[1]] += m
        at[name] = (turn, x * GRID, y * GRID)
        used_h = max(used_h, y + m.shape[0])
    return used_h, at


def arrange(regions, size, tries, workers):
    """Where every region goes in an atlas of ``size`` pixels: name -> (quarter turns, x, y of its cut-out region)."""
    shapes = {}
    for name, mask in regions.items():
        wide = _grow(mask, GAP // 2)
        shapes[name] = {turn: _coarse(np.rot90(wide, turn)) for turn in range(4)}
    area = {n: int(s[0][0].sum()) for n, s in shapes.items()}
    span = {n: max(s[0][0].shape) for n, s in shapes.items()}
    total = sum(area.values()) * GRID * GRID / (size[0] * size[1])
    print(f"{len(shapes)} sprites, their cards with {GAP} px between them cover {total * 100:.0f} % of {size[0]}x{size[1]}", flush=True)
    jobs = []
    for seed in range(tries):
        rng = random.Random(seed)
        weight = {n: (span[n] if seed % 2 else area[n] ** 0.5 * 1.3) * rng.uniform(1.0 - 0.02 * (seed % 12), 1.0) for n in shapes}
        jobs.append((sorted(shapes, key=lambda n: -weight[n]), shapes, (size[0] // GRID, size[1] // GRID), seed))
    best, failed = None, {}
    with concurrent.futures.ProcessPoolExecutor(workers) as pool:
        for used_h, at in pool.map(_try, jobs):
            if used_h is None:
                failed[at] = failed.get(at, 0) + 1
            elif best is None or used_h < best[0]:
                best = (used_h, at)
    if best is None:
        raise SystemExit(f"the leaves don't fit in {size[0]}x{size[1]} (left over: {failed})")
    print(f"packed: {best[0] * GRID} of {size[1]} rows, {tries - sum(failed.values())} of {tries} tries fitted", flush=True)
    return best[1], shapes


def _fill(picture, known):
    """Spreads the colours at ``known`` over the rest of a picture (0..255 floats), so no mip level mixes in black."""
    levels = [(picture * known[..., None], known.astype(np.float32))]
    while min(levels[-1][1].shape) > 1:
        c, k = levels[-1]
        h, w = k.shape
        c, k = c[:h // 2 * 2, :w // 2 * 2], k[:h // 2 * 2, :w // 2 * 2]
        levels.append((c.reshape(h // 2, 2, w // 2, 2, -1).sum(axis=(1, 3)), k.reshape(h // 2, 2, w // 2, 2).sum(axis=(1, 3))))
    c, k = levels[-1]
    out = np.broadcast_to(c.sum(axis=(0, 1)) / max(k.sum(), 1e-6), c.shape)
    for c, k in levels[::-1]:
        up = out.repeat(2, axis=0).repeat(2, axis=1) if out.shape[:2] != k.shape else out
        up = np.pad(up, ((0, max(0, k.shape[0] - up.shape[0])), (0, max(0, k.shape[1] - up.shape[1])), (0, 0)), mode="edge")
        out = np.where(k[..., None] > 0, c / np.maximum(k, 1e-6)[..., None], up[:k.shape[0], :k.shape[1]])
    return out


def build(folder, out_dir, tries=96, workers=8):
    """Packs the atlas; writes its pictures to ``out_dir`` and ``sprites.json``. Returns the sprite records.

    If the leaves don't fit, ``sprites.json`` is left as it was.
    """
    before = None
    if os.path.exists(plants.SHARED_INDEX):
        with open(plants.SHARED_INDEX, newline="") as f:
            before = f.read()
    try:
        return _build(folder, out_dir, tries, workers)
    except BaseException:       # (SystemExit too: the index has no places in it while the workers measure outlines)
        if before is not None:
            with open(plants.SHARED_INDEX, "w", newline="") as f:
                f.write(before)
        raise


def _build(folder, out_dir, tries, workers):
    cells = read_cells(folder)
    raw = os.path.join(folder, "jungle_atlases.json")
    source = raw if os.path.exists(raw) else plants.SHARED_INDEX      # the leaves' proportions
    with open(source) as f:
        known = json.load(f)
    known = known.get("sprites", known)
    records = {}
    for group, names in SPRITES.items():
        for name in names:
            rec = {k: known[name][k] for k in ("aspect", "pivot", "hub") if k in known[name]}
            alpha = cells[name]["albedo"][..., 3]
            rec.update(atlas=group, cell=[alpha.shape[1], alpha.shape[0]], map=[0.0, 0.0, 1.0, 0.0, 0.0, 1.0], **measure(alpha))
            records[name] = rec
    with open(plants.SHARED_INDEX, "w", newline="\n") as f:       # (for the workers below, without places yet)
        json.dump({"sprites": records}, f)
    polygons = {}
    with concurrent.futures.ProcessPoolExecutor(workers) as pool:
        for shapes in pool.map(_shapes, plants.SPECIES):
            for name, polys in shapes.items():
                polygons.setdefault(name, set()).update(polys)
    regions = {n: _region(rec, sorted(polygons.get(n, ()))) for n, rec in records.items()}
    size = (WIDTH, HEIGHT)
    at, shapes = arrange(regions, size, tries, workers)

    sheet = {k: np.zeros((HEIGHT, WIDTH, 3), np.float32) for k in MAPS}
    alpha = np.zeros((HEIGHT, WIDTH), np.uint8)
    leaf = np.zeros((HEIGHT, WIDTH), bool)
    card = np.zeros((HEIGHT, WIDTH), bool)
    for name, (turn, x, y) in at.items():
        rec, cell = records[name], cells[name]
        w, h = rec["cell"]
        _, ox, oy = shapes[name][turn]
        # Where the bordered, turned picture's corner lands: the cut-out region of `_coarse` was grown by GAP / 2 first.
        left, top = x - ox + GAP // 2, y - oy + GAP // 2
        room = np.rot90(regions[name], turn)
        pics = {}
        for kind in MAPS:
            p = np.pad(cell[kind].astype(np.float32), ((BORDER, BORDER), (BORDER, BORDER), (0, 0)), mode="edge")
            p = np.rot90(p, turn)
            if kind == "normal" and turn:       # x right, y up turn with the picture
                v = p[..., :2] - 127.5
                c, s = ((1, 0), (0, 1), (-1, 0), (0, -1))[turn]
                p = np.dstack([c * v[..., 0] - s * v[..., 1] + 127.5, s * v[..., 0] + c * v[..., 1] + 127.5, p[..., 2]])
            pics[kind] = p
        a = np.zeros((h + 2 * BORDER, w + 2 * BORDER), np.uint8)
        a[BORDER:-BORDER, BORDER:-BORDER] = cell["albedo"][..., 3]
        a = np.rot90(a, turn)
        ys, xs = np.nonzero(room)
        ty, tx = ys + top, xs + left
        assert ty.min() >= 0 and tx.min() >= 0 and ty.max() < HEIGHT and tx.max() < WIDTH and not card[ty, tx].any(), name
        card[ty, tx] = True
        alpha[ty, tx] = a[ys, xs]
        leaf[ty, tx] = a[ys, xs] > 127
        for kind in MAPS:
            sheet[kind][ty, tx] = pics[kind][ys, xs, :3]
        # the affine map from (across, up) to the atlas, v up
        th, tw = room.shape
        def place(a_, b_):
            px, py = BORDER + PAD + a_ * (w - 2 * PAD), BORDER + h - PAD - b_ * (h - 2 * PAD)
            fw, fh = w + 2 * BORDER, h + 2 * BORDER
            for _ in range(turn):       # np.rot90, counter-clockwise: (x, y) -> (y, width - x)
                px, py, fw, fh = py, fw - px, fh, fw
            return (left + px) / WIDTH, 1.0 - (top + py) / HEIGHT
        o, u, v = place(0, 0), place(1, 0), place(0, 1)
        rec["map"] = [o[0], o[1], u[0] - o[0], u[1] - o[1], v[0] - o[0], v[1] - o[1]]
    os.makedirs(out_dir, exist_ok=True)
    for kind in MAPS:
        full = np.clip(np.rint(_fill(sheet[kind], leaf if kind == "albedo" else card)), 0, 255).astype(np.uint8)
        if kind == "albedo":
            keep = leaf[..., None]
            full = np.dstack([np.where(keep, sheet[kind], full).astype(np.uint8), alpha])
        Image.fromarray(full).save(os.path.join(out_dir, f"jungle_leaves_{kind}.png"))
    with open(plants.SHARED_INDEX, "w", newline="\n") as f:
        f.write('{"size": [%d, %d], "sprites": {\n' % size)
        f.write(",\n".join(f' {json.dumps(n)}: {json.dumps(records[n])}' for n in sorted(records)))
        f.write("\n}}\n")
    print(f"leaves cover {leaf.mean() * 100:.0f} %, their cards {card.mean() * 100:.0f} %", flush=True)
    return records


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--from", dest="folder", default=lv.DEFAULT_OUT, help="folder with the three atlases of leaves.py")
    ap.add_argument("--out", default=lv.DEFAULT_OUT, help="folder for the shared atlas")
    ap.add_argument("--tries", type=int, default=96, help="orders to try packing in; the tightest is kept")
    ap.add_argument("--jobs", type=int, default=8, help="processes")
    args = ap.parse_args(argv)
    build(args.folder, args.out, args.tries, args.jobs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
