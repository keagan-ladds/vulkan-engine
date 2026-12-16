#!/usr/bin/env python3
"""Hand-painted markings of the militia outpost (ART_DIRECTION 3.4): the checkpoint sign and the
faction emblem, painted as images (numpy + Pillow) and laid on as alpha decals.

Invented content only: the "Ridge Volunteers" buffalo-head emblem on a dark red disc, and the
words STOP, CHECKPOINT and RV-7. Brush edges are ragged, strokes wobble and drip, the paint is
chalky and flakes off where the noise says so.

    import paint
    img = paint.sign_image()               # bpy image, packed
    mat = paint.decal_material("mo_sign_paint", img)
"""
from __future__ import annotations

import math
import os
import random

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
OFF_WHITE = (201, 196, 179)        # #c9c4b3
RED = (138, 58, 46)                # #8a3a2e
DARK_RED = (104, 34, 28)
BLACK = (29, 27, 24)

_cache = {}


def _font(px):
    try:
        return ImageFont.truetype(FONT, px)
    except OSError:
        return ImageFont.load_default(px)


def _fbm(h, w, cell, seed, octaves=4):
    r = np.random.default_rng(seed)
    out = np.zeros((h, w))
    amp, tot = 1.0, 0.0
    for o in range(octaves):
        c = max(2, int(cell / 2 ** o))
        grid = r.random((h // c + 3, w // c + 3))
        img = Image.fromarray((grid * 255).astype(np.uint8)).resize((w + 2 * c, h + 2 * c), Image.BICUBIC)
        out += amp * np.asarray(img, dtype=float)[c:c + h, c:c + w] / 255.0
        tot += amp
        amp *= 0.5
    return out / tot


def _ragged(mask, seed, blur=2.5, amount=0.35, cell=6):
    """Brush edge: blur the stroke mask, add fine noise, threshold again."""
    m = Image.fromarray((mask * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(blur))
    a = np.asarray(m, dtype=float) / 255.0
    n = _fbm(*mask.shape, cell, seed, octaves=2)
    return np.clip((a + amount * (n - 0.5) - 0.5) * 8.0 + 0.5, 0.0, 1.0)


def _drips(mask, r, count, max_len, width=(3, 6)):
    """Runs of paint from the lower edges of strokes."""
    h, w = mask.shape
    ys, xs = np.nonzero((mask > 0.5) & (np.roll(mask, -1, axis=0) < 0.5))
    out = mask.copy()
    if len(xs) == 0:
        return out
    for _ in range(count):
        i = r.randrange(len(xs))
        x, y = xs[i], ys[i]
        ln = r.randint(max_len // 4, max_len)
        wd = r.randint(*width)
        for k in range(ln):
            t = k / ln
            ww = max(1, int(wd * (1.0 - 0.5 * t)))
            yy = min(h - 1, y + k)
            out[yy, max(0, x - ww // 2):min(w, x + ww // 2 + 1)] = 1.0
        yy = min(h - 1, y + ln)
        out[max(0, yy - wd // 2):min(h, yy + wd // 2 + 1), max(0, x - wd // 2):min(w, x + wd // 2 + 1)] = 1.0
    return out


def _text_mask(shape, text, x0, y0, px, r, spacing=0.06, wobble=2.5):
    """Letters painted one at a time: each a little off size, off line and off upright."""
    h, w = shape
    out = np.zeros(shape)
    x = x0
    for ch in text:
        if ch == " ":
            x += int(px * 0.4)
            continue
        f = _font(int(px * r.uniform(0.95, 1.05)))
        box = f.getbbox(ch)
        cw, chh = box[2] - box[0], box[3] - box[1]
        tile = Image.new("L", (cw + 40, chh + 40), 0)
        ImageDraw.Draw(tile).text((20 - box[0], 20 - box[1]), ch, fill=255, font=f)
        tile = tile.rotate(r.uniform(-wobble, wobble), resample=Image.BICUBIC, expand=False)
        a = np.asarray(tile, dtype=float) / 255.0
        yy = y0 + box[1] + int(r.uniform(-0.03, 0.03) * px) - 20          # glyphs keep their baseline
        xx = x - 20
        ya, xa = max(0, yy), max(0, xx)
        yb, xb = min(h, yy + a.shape[0]), min(w, xx + a.shape[1])
        if yb > ya and xb > xa:
            out[ya:yb, xa:xb] = np.maximum(out[ya:yb, xa:xb], a[ya - yy:yb - yy, xa - xx:xb - xx])
        x += cw + int(px * spacing * r.uniform(0.7, 1.4))
    return out


def text_width(text, px, spacing=0.06):
    f = _font(px)
    return sum((f.getbbox(c)[2] - f.getbbox(c)[0] + int(px * spacing)) if c != " " else int(px * 0.4) for c in text)


def _buffalo(size, seed):
    """The emblem's buffalo head (front view) as a mask, ``size`` px square; head, boss and horns."""
    S = 4 * size                                  # supersampled
    img = Image.new("L", (S, S), 0)
    d = ImageDraw.Draw(img)
    P = lambda x, y: (S * (0.5 + 0.5 * x), S * (0.5 - 0.5 * y))   # noqa: E731  (-1..1, y up)
    head = [(-0.24, 0.26), (0.24, 0.26), (0.27, 0.05), (0.2, -0.25), (0.15, -0.5), (0.1, -0.6), (-0.1, -0.6),
            (-0.15, -0.5), (-0.2, -0.25), (-0.27, 0.05)]
    d.polygon([P(*p) for p in head], fill=255)
    d.ellipse([P(-0.17, -0.42), P(0.17, -0.66)], fill=255)                    # muzzle
    for s in (-1, 1):
        d.polygon([P(s * 0.22, 0.12), P(s * 0.48, 0.1), P(s * 0.5, 0.0), P(s * 0.25, -0.03)], fill=255)   # ears
        # horn: boss over the forehead, sweeping down and out, the tip hooking up and in
        pts = [(0.0, 0.34), (0.2, 0.36), (0.4, 0.3), (0.56, 0.17), (0.66, 0.03), (0.74, 0.06), (0.8, 0.18),
               (0.79, 0.34), (0.72, 0.46)]
        for k in range(len(pts) - 1):
            for t in np.linspace(0.0, 1.0, 12):
                x = pts[k][0] + (pts[k + 1][0] - pts[k][0]) * t
                y = pts[k][1] + (pts[k + 1][1] - pts[k][1]) * t
                q = (k + t) / (len(pts) - 1)
                rad = 0.13 * (1.0 - q) ** 0.8 + 0.018
                cx, cy = P(s * x, y)
                rr = rad * S / 2
                d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], fill=255)
    for s in (-1, 1):                                                         # eyes and nostrils left bare
        cx, cy = P(s * 0.13, 0.0)
        d.ellipse([cx - S * 0.025, cy - S * 0.02, cx + S * 0.025, cy + S * 0.02], fill=0)
        cx, cy = P(s * 0.07, -0.52)
        d.ellipse([cx - S * 0.018, cy - S * 0.025, cx + S * 0.018, cy + S * 0.025], fill=0)
    img = img.resize((size, size), Image.LANCZOS)
    return np.asarray(img, dtype=float) / 255.0


def _compose(layers, h, w, seed, coverage=0.82, chalk=0.25):
    """Layers (mask, sRGB colour) painted in order over nothing; flaking where fbm is low, chalky
    where it is high. Returns an RGBA float array, top row first."""
    col = np.zeros((h, w, 3))
    alpha = np.zeros((h, w))
    for mask, rgb in layers:
        a = mask[..., None]
        col = col * (1.0 - a) + np.array(rgb, dtype=float)[None, None, :] / 255.0 * a
        alpha = np.maximum(alpha, mask)
    flake = _fbm(h, w, 40, seed + 1)
    fine = _fbm(h, w, 6, seed + 2, octaves=2)
    keep = np.clip(((flake * 0.7 + fine * 0.3) - (1.0 - coverage)) * 14.0, 0.0, 1.0)
    alpha *= keep
    ch = np.clip(_fbm(h, w, 90, seed + 3) * chalk * 1.6, 0.0, 0.6)[..., None]
    col = col * (1.0 - ch) + np.array([0.78, 0.74, 0.66]) * ch
    col *= (0.9 + 0.1 * fine)[..., None]
    return np.dstack([np.clip(col, 0, 1), alpha])


def _to_image(name, arr):
    import bpy
    img = bpy.data.images.new(name, arr.shape[1], arr.shape[0], alpha=True)
    img.pixels.foreach_set(np.ascontiguousarray(arr[::-1]).ravel().astype(np.float32))
    img.pack()
    return img


def sign_array(seed=7):
    """The checkpoint sign, 1 px = 1 mm (1180 x 610): white ground, CHECKPOINT / STOP / emblem RV-7."""
    h, w = 610, 1180
    r = random.Random(seed)
    yy, xx = np.mgrid[0:h, 0:w]
    ground = np.ones((h, w))
    ground *= ((np.abs(xx - w / 2) < w / 2 - 14 + 10 * np.sin(yy / 37.0)) & (np.abs(yy - h / 2) < h / 2 - 10)).astype(float)
    ground = _ragged(ground, seed, blur=4, amount=0.6, cell=10)
    for k in (1, 2):                                     # no paint across the gaps between boards
        ground[abs(yy - k * h / 3) < 4] = 0.0
    tw = text_width("CHECKPOINT", 120)
    top = _text_mask((h, w), "CHECKPOINT", (w - tw) // 2, 40, 120, r)
    tw = text_width("STOP", 250)
    stop = _text_mask((h, w), "STOP", (w - tw) // 2 + 20, 190, 250, r, wobble=1.5)
    rv = _text_mask((h, w), "RV-7", 650, 470, 105, r)
    disc = (np.hypot(xx - 520, yy - 530) < 62).astype(float)
    bull = np.zeros((h, w))
    bull[530 - 55:530 + 55, 520 - 55:520 + 55] = _buffalo(110, seed)
    layers = [(ground, (176, 166, 144)),                # the white has yellowed
              (_drips(_ragged(top, seed + 4), r, 6, 40), BLACK),
              (_drips(_ragged(stop, seed + 5, blur=3.5), r, 10, 70, (4, 8)), RED),
              (_ragged(disc, seed + 6), DARK_RED), (_ragged(bull * disc, seed + 7, blur=1.2), OFF_WHITE),
              (_drips(_ragged(rv, seed + 8), r, 4, 30), BLACK)]
    for k in (1, 2):
        for m, _c in layers[1:]:
            m[abs(yy - k * h / 3) < 4] = 0.0
    return _compose(layers, h, w, seed, coverage=0.74, chalk=0.2)        # years of sun: the boards show through


def emblem_array(seed=11):
    """The faction emblem stencilled on the tower: a 600 mm disc and RV-7 under it (800 x 800 px)."""
    h = w = 800
    r = random.Random(seed)
    yy, xx = np.mgrid[0:h, 0:w]
    disc = _ragged((np.hypot(xx - 400, yy - 330) < 300).astype(float), seed, blur=5, amount=0.7, cell=12)
    bull = np.zeros((h, w))
    bull[330 - 260:330 + 260, 400 - 260:400 + 260] = _buffalo(520, seed)
    tw = text_width("RV-7", 130)
    rv = _text_mask((h, w), "RV-7", (w - tw) // 2, 655, 130, r)
    layers = [(_drips(disc, r, 7, 60, (5, 9)), DARK_RED), (_ragged(bull, seed + 1, blur=2.0), OFF_WHITE),
              (_drips(_ragged(rv, seed + 2), r, 5, 45), OFF_WHITE)]
    return _compose(layers, h, w, seed, coverage=0.72, chalk=0.45)


def stencil_array(lines, w, h, rgb=OFF_WHITE, seed=21, coverage=0.93):
    """Sprayed stencil lettering: ``lines`` = [(text, x, y, px)], soft overspray, straight letters,
    a wider letter spacing; transparent elsewhere (w x h px, 1 px = 1 mm)."""
    r = random.Random(seed)
    m = np.zeros((h, w))
    for text, x, y, px in lines:
        m = np.maximum(m, _text_mask((h, w), text, x, y, px, r, spacing=0.16, wobble=0.4))
    hard = _ragged(m, seed, blur=1.0, amount=0.12, cell=3)
    spray = np.asarray(Image.fromarray((m * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(5)), dtype=float) / 255.0
    mask = np.maximum(hard, 0.35 * spray)
    runs = _drips(hard, r, 3, 25, (2, 3))
    return _compose([(np.maximum(mask, runs), rgb)], h, w, seed, coverage=coverage, chalk=0.15)


def stencil_image(key, lines, w, h, rgb=OFF_WHITE, seed=21):
    if key not in _cache:
        _cache[key] = _to_image("mo_" + key, stencil_array(lines, w, h, rgb, seed))
    return _cache[key]


def sign_image():
    if "sign" not in _cache:
        _cache["sign"] = _to_image("mo_sign", sign_array())
    return _cache["sign"]


def emblem_image():
    if "emblem" not in _cache:
        _cache["emblem"] = _to_image("mo_emblem", emblem_array())
    return _cache["emblem"]


def decal_material(name, img):
    """Paint on a surface: the image's colour, alpha for bare patches, a little brush relief."""
    import bpy  # noqa: F401
    import common as hs
    if name in _cache:
        return _cache[name]
    mat, g = hs.new_material(name)
    uv = g.node("ShaderNodeUVMap", uv_map="UVMap").outputs["UV"]
    tex = g.node("ShaderNodeTexImage", image=img, interpolation="Linear", extension="CLIP")
    g.link(uv, tex.inputs["Vector"])
    a = tex.outputs["Alpha"]
    dust = hs.mask_noise(g, scale_m=0.15, threshold=0.5, softness=0.4, space="object", per_object=True, seed=3)
    col = g.mix(g.math("MULTIPLY", dust, 0.35), tex.outputs["Color"], (0.3, 0.17, 0.09, 1.0), "RGBA")
    rgh = g.map_range(dust, 0.0, 1.0, 0.62, 0.85)
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.3
    bump.inputs["Distance"].default_value = 0.0004
    g.link(a, bump.inputs["Height"])
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, normal=bump.outputs["Normal"]), alpha=a, specular=0.35)
    _cache[name] = mat
    return mat


if __name__ == "__main__":
    out = os.environ.get("MILITIA_OUT", os.path.join(os.path.dirname(os.path.abspath(__file__)), ".cache", "out"))
    os.makedirs(out, exist_ok=True)
    for key, arr in (("sign", sign_array()), ("emblem", emblem_array())):
        bg = np.array([0.36, 0.3, 0.24])                 # on weathered wood / rusty sheet, for a look
        rgb = arr[..., :3] * arr[..., 3:] + bg * (1.0 - arr[..., 3:])
        path = os.path.join(out, "paint_%s.png" % key)
        Image.fromarray((rgb * 255).astype(np.uint8)).save(path)
        print(path)
