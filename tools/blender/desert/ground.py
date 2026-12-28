#!/usr/bin/env python3
"""The Namib desert's ground: Poly Haven sand, gravel and riverbed scans as terrain materials.

    python3 ground.py [--assets DIR] [--cache DIR]

Writes ``<assets>/textures/desert/<name>_albedo.jpg``, ``_normal.jpg`` (OpenGL, +Y up), ``_roughness.jpg``,
``_ao.jpg`` and ``_height.jpg``, the maps a terrain layer takes (ve::TerrainMaterial), and ``ground.json``
(source, licence and the metres one repeat covers; ``game_scene.py`` reads it). Colour and normal are 2K for the
ground seen at the feet and 1K for the clay pan and the granite, the rest 1K. ``dune_ripples`` is composed here: the
slip-face sand with generated wind ripples (the dunes' gentle slopes; their slip faces stay smooth). Needs Pillow and
numpy, no Blender. Downloads are untrusted data: they are only written to the cache folder, never run.
"""
import argparse
import json
import os
import shutil
import urllib.parse
import urllib.request

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
AGENT = {"User-Agent": "asset-fetcher/1.0"}  # generic on purpose: says nothing about the project
ALLOWED_HOSTS = ("api.polyhaven.com", "dl.polyhaven.org")

#: name: (Poly Haven texture, what it is in the desert, resolution of colour and normal)
SETS = {
    "dune_slip": ("red_sand", "fine wind-blown sand as it lies on a slip face, smooth (the rippled flanks are composed from it)", "2k"),
    "gravel_plain": ("gravelly_sand", "Namaqualand gravel and grit: the gravel plains", "2k"),
    "river_sand": ("sandy_gravel", "pale sand and grit: the bed of the dry river", "2k"),
    "stony_ground": ("dry_ground_rocks", "dry earth strewn with stones: the river banks and the foot of the granite hill", "2k"),
    "clay_pan": ("mud_cracked_dry_03", "dried clay broken into plates: the white pan where the river ends among the dunes", "1k"),
    "granite": ("rock_boulder_dry", "pale weathered granite with lichen: the hill's bare rock (the terrain's steep-slope material)", "1k"),
}
#: The wind ripples composed onto the slip-face sand for the dunes' gentler slopes: ripples a hand apart, a few millimetres
#: high, with a long gentle windward side and a short steep lee, wandering, forking and fading as real ones do.
RIPPLES_PER_TILE = 24      # across the tile's 3 m: one every 12.5 cm
RIPPLE_SLANT = 2           # ripples per tile along the other axis (a slight diagonal; whole numbers keep the tile seamless)
RIPPLE_HEIGHT_M = 0.01
RIPPLE_LEE = 0.28          # the steep side's share of each ripple
#: (our map, Poly Haven's map key, resolution, jpg quality)
MAPS = (("albedo", "Diffuse", None, 88), ("normal", "nor_gl", None, 86), ("roughness", "Rough", "1k", 84), ("ao", "AO", "1k", 84),
        ("height", "Displacement", "1k", 86))
#: A scan's occlusion is kept as its pits only (each texel against the most open ground this near it, in metres):
#: in the engine it also shadows the sun (TerrainMaterial::microShadow), where a broad dark area would be a stain.
AO_OPEN_M = 0.04


def fetch(url, path):
    """Downloads ``url`` (https on a Poly Haven host only) to ``path`` unless it is there already."""
    parts = urllib.parse.urlparse(url)
    if parts.scheme != "https" or parts.hostname not in ALLOWED_HOSTS:
        raise ValueError("refusing to fetch " + url)
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=120) as response, open(path + ".part", "wb") as f:
        shutil.copyfileobj(response, f)
    os.replace(path + ".part", path)


def open_ground(ao, texel_m):
    """A seamless occlusion map (floats, 0..1; ``texel_m`` metres a texel) with its open ground at 1 everywhere:
    each texel divided by the most open one within AO_OPEN_M of it (that envelope smoothed over the same distance)."""
    reach = max(1, int(round(AO_OPEN_M / texel_m)))
    envelope = ao
    for axis in (0, 1):
        widest = envelope
        for d in range(1, reach + 1):
            widest = np.maximum(widest, np.maximum(np.roll(envelope, d, axis), np.roll(envelope, -d, axis)))
        envelope = widest
    for axis in (0, 1):
        total = envelope.copy()
        for d in range(1, reach + 1):
            total += np.roll(envelope, d, axis) + np.roll(envelope, -d, axis)
        envelope = total / (2 * reach + 1)
    return np.clip(ao / np.maximum(envelope, 0.05), 0.0, 1.0)


def periodic_noise(n, freq, seed, terms=24):
    """Smooth noise, about -1..1, on an n x n tile that repeats seamlessly: a sum of waves of whole-number frequency
    up to ``freq`` cycles across the tile."""
    rng = np.random.default_rng(seed)
    u = np.arange(n, dtype=np.float32) / n
    uu, vv = np.meshgrid(u, u)
    total = np.zeros((n, n), np.float32)
    for _ in range(terms):
        fx, fy = rng.integers(-freq, freq + 1, 2)
        if fx == 0 and fy == 0:
            fx = 1
        total += np.sin(2.0 * np.pi * (fx * uu + fy * vv) + rng.uniform(0, 2 * np.pi)).astype(np.float32)
    return total / np.sqrt(terms / 2.0)


def compose_ripples(out, base, name, info):
    """Wind ripples on the ``base`` sand: writes ``name``'s five maps (same tile, same size) and returns its report."""
    albedo = np.asarray(Image.open(os.path.join(out, base + "_albedo.jpg")).convert("RGB"), np.float32) / 255.0
    normal = np.asarray(Image.open(os.path.join(out, base + "_normal.jpg")).convert("RGB"), np.float32) / 255.0
    n = albedo.shape[0]
    u = np.arange(n, dtype=np.float32) / n
    uu, vv = np.meshgrid(u, u)                      # uu across (x), vv down the rows
    warp = 0.3 * periodic_noise(n, 2, 11) + 0.08 * periodic_noise(n, 5, 12) + 0.025 * periodic_noise(n, 13, 13)
    phase = RIPPLES_PER_TILE * vv + RIPPLE_SLANT * uu + warp
    t = phase - np.floor(phase)
    lin = np.where(t < 1.0 - RIPPLE_LEE, t / (1.0 - RIPPLE_LEE), (1.0 - t) / RIPPLE_LEE)
    profile = 0.5 - 0.5 * np.cos(np.pi * lin)    # rounded crest and trough
    amp = np.clip(0.65 + 0.45 * periodic_noise(n, 4, 14), 0.15, 1.0)
    h = profile * amp
    texel = info["metres"][0] / n
    gy, gx = np.gradient(h * RIPPLE_HEIGHT_M, texel)           # per metre: along rows (down) and across
    # OpenGL normal map: red = +x (right), green = +y (up the image, against the rows)
    nx = -gx + (normal[..., 0] * 2.0 - 1.0) * 0.35
    ny = gy + (normal[..., 1] * 2.0 - 1.0) * 0.35
    nz = np.ones_like(nx)
    length = np.sqrt(nx * nx + ny * ny + nz * nz)
    packed = np.stack([nx / length, ny / length, nz / length], -1) * 0.5 + 0.5
    Image.fromarray(np.uint8(np.clip(packed, 0, 1) * 255 + 0.5)).save(os.path.join(out, name + "_normal.jpg"), quality=88, optimize=True,
                                                                      subsampling=0)
    shade = (0.95 + 0.1 * h)[..., None]          # crests of finer, paler grains
    Image.fromarray(np.uint8(np.clip(albedo * shade, 0, 1) * 255 + 0.5)).save(os.path.join(out, name + "_albedo.jpg"), quality=88, optimize=True)
    small = Image.fromarray(np.uint8(h * 255 + 0.5)).resize((1024, 1024), Image.LANCZOS)
    base_h = Image.open(os.path.join(out, base + "_height.jpg")).convert("L").resize((1024, 1024))
    height = np.asarray(small, np.float32) * 0.8 + np.asarray(base_h, np.float32) * 0.2
    Image.fromarray(np.uint8(np.clip(height, 0, 255))).save(os.path.join(out, name + "_height.jpg"), quality=86, optimize=True)
    for kind in ("roughness", "ao"):
        shutil.copyfile(os.path.join(out, "%s_%s.jpg" % (base, kind)), os.path.join(out, "%s_%s.jpg" % (name, kind)))
    print("%s: %s with wind ripples every %.1f cm" % (name, base, 100.0 * info["metres"][0] / RIPPLES_PER_TILE))
    return dict(info, why="the slip-face sand with wind ripples composed onto it: the dunes' gentler slopes",
                ripples_m=round(info["metres"][0] / RIPPLES_PER_TILE, 4))


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder; the maps go into its textures/desert")
    ap.add_argument("--cache", default=os.path.join(HERE, ".cache", "ground"), help="where the downloads are kept")
    args = ap.parse_args(argv)
    out = os.path.join(args.assets, "textures", "desert")
    os.makedirs(out, exist_ok=True)
    report = {}
    for name, (asset, why, res_main) in SETS.items():
        folder = os.path.join(args.cache, asset)
        fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
        fetch("https://api.polyhaven.com/info/" + asset, os.path.join(folder, "info.json"))
        with open(os.path.join(folder, "files.json")) as f:
            files = json.load(f)
        with open(os.path.join(folder, "info.json")) as f:
            info = json.load(f)
        metres = [round(float(d) / 1000.0, 2) for d in info.get("dimensions", [2000, 2000])[:2]]
        for kind, key, res, quality in MAPS:
            url = files[key][res or res_main]["jpg"]["url"]
            src = os.path.join(folder, os.path.basename(urllib.parse.urlparse(url).path))
            fetch(url, src)
            img = Image.open(src).convert("RGB" if kind in ("albedo", "normal") else "L")
            if kind == "ao":
                pits = open_ground(np.asarray(img, np.float32) / 255.0, metres[0] / img.size[0])
                img = Image.fromarray(np.uint8(pits * 255.0 + 0.5))
            img.save(os.path.join(out, "%s_%s.jpg" % (name, kind)), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
        report[name] = {"source": "https://polyhaven.com/a/" + asset, "license": "CC0", "metres": metres, "why": why}
        print("%s: %s, %.2f m per repeat" % (name, asset, metres[0]))
    report["dune_ripples"] = compose_ripples(out, "dune_slip", "dune_ripples", report["dune_slip"])
    with open(os.path.join(out, "ground.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
