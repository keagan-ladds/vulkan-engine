"""The homestead yard's ground in the sandbox: the look-dev's soil scans as terrain materials.

    python3 game_ground.py [--assets DIR] [--cache DIR]

Writes ``<assets>/textures/homestead/<name>_albedo.jpg``, ``_normal.jpg`` (OpenGL, +Y up), ``_roughness.jpg``,
``_ao.jpg`` and ``_height.jpg``, the maps a terrain layer takes (ve::TerrainMaterial), and ``ground.json``
(source, licence, the metres one repeat covers and, for a composed soil, its relief in metres;
``game_scene.py`` reads it). The scans are Poly Haven's (CC0), the ones ``environment.py`` lays in the yard.

``yard_dust`` is a scan as it comes (2K). ``yard_soil`` is composed here the way ``environment.py`` builds the
yard's material: compacted red earth with patches of stony ground breaking through it along their relief. A
terrain node blends three layers at most (ve::TerrainLod), so what the look-dev mixes from two scans and a noise
has to arrive as one layer for the yard to keep its dust and the veld around it. Needs Pillow and numpy, no Blender.
"""
import argparse
import json
import os
import shutil
import urllib.request

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
AGENT = {"User-Agent": "asset-fetcher/1.0"}

# name: Poly Haven texture
SETS = {
    "yard_dust": "sandy_gravel_02",     # the loose, gravelly dust of the swept yard (environment.py: DUST_TINT)
}
MAPS = (("albedo", "Diffuse", 88), ("normal", "nor_gl", 84), ("roughness", "Rough", 84), ("ao", "AO", 84), ("height", "Displacement", 84))

# The yard's soil. Each scan: Poly Haven texture, metres one repeat covers here (a whole number of them fits the
# composed tile), the relief of its height map in metres (assets.json: displacement_scale_m) and its tint
# (environment.py: BASE_TINT, ROCKY_TINT). The stony ground is laid a quarter smaller than life, 3 m instead of
# 4 m, which puts its 2K maps on the tile texel for texel.
SOIL_M = 6.0                      # metres the composed tile covers
SOIL_PX = 4096                    # 1.5 mm a texel
SOIL_EARTH = ("red_dirt_mud_01", 1.5, 0.0316, (1.05, 1.00, 0.95))
SOIL_STONY = ("dry_ground_rocks", 3.0, 0.0473, (0.81, 0.65, 0.61))
SOIL_STONY_SHARE = 0.5            # of the tile the stony patches reach into
SOIL_STONY_FULL = 0.85            # how far a patch's middle goes over to the stony ground
SOIL_PATCH_M = (2.4, 0.35)        # the patches' noise: longest and shortest wavelength, metres
SOIL_HEIGHT_BLEND = 0.4           # as hs.mix_layers: how much the relief decides where one soil gives way
SOIL_HEIGHT_RANGE_M = 0.01
SOIL_SOFTNESS = 0.15
SOIL_RETILE_M = (1.1, 0.3)        # the noise that swaps between two copies of the earth scan (hides its 1.5 m repeat)
# A scan's occlusion map is kept as its pits only: each texel against the most open ground within this distance
# of it. The maps differ in their base level (the stony scan's reads 0.5 where nothing stands over it) and hold
# broad darker areas, and in the engine the map also shadows the sun (TerrainMaterial::microShadow): a pit a
# few centimetres wide does hide from a low sun, a hand-wide hollow does not, and would show as a stain.
AO_OPEN_M = 0.04


def fetch(url, path):
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=120) as response, open(path + ".part", "wb") as f:
        shutil.copyfileobj(response, f)
    os.replace(path + ".part", path)


def scan(cache, asset):
    """A scan's 2K maps as float arrays (0..1): colour (linear), normal xy (-1..1, averaging to none), roughness,
    AO and height. ``cache`` is the download folder."""
    folder = os.path.join(cache, asset)
    fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
    with open(os.path.join(folder, "files.json")) as f:
        files = json.load(f)
    out = {}
    for kind, key, _ in MAPS:
        url = files[key]["2k"]["jpg"]["url"]
        src = os.path.join(folder, os.path.basename(url))
        fetch(url, src)
        a = np.asarray(Image.open(src).convert("RGB" if kind in ("albedo", "normal") else "L"), np.float32) / 255.0
        if kind == "albedo":
            a = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
        elif kind == "normal":
            a = a[..., :2] * 2.0 - 1.0
            a -= a.reshape(-1, 2).mean(0)     # a scan photographed on a slight slope would light the whole yard from one side
        out[kind] = a
    return out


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


def laid(maps, metres, quarter_turns=0, shift=(0.0, 0.0)):
    """A scan's maps over the whole soil tile, ``metres`` a repeat, turned by quarter turns and shifted by a
    fraction of a repeat (both keep it seamless)."""
    px = int(round(SOIL_PX * metres / SOIL_M))
    times = SOIL_PX // px
    assert px * times == SOIL_PX, "%.2f m does not divide the %.1f m tile" % (metres, SOIL_M)
    out = {}
    for kind, a in maps.items():
        channels = [a] if a.ndim == 2 else [a[..., c] for c in range(a.shape[2])]
        channels = [np.asarray(Image.fromarray(c).resize((px, px), Image.LANCZOS), np.float32) for c in channels]
        a = channels[0] if len(channels) == 1 else np.stack(channels, -1)
        a = np.rot90(a, quarter_turns % 4)
        if kind == "normal":
            for _ in range(quarter_turns % 4):                    # the picture turned anticlockwise: so do its slopes
                a = np.stack([-a[..., 1], a[..., 0]], -1)
        a = np.roll(a, (int(shift[1] * px), int(shift[0] * px)), (0, 1))
        out[kind] = np.tile(a, (times, times) + (1,) * (a.ndim - 2))
    return out


def patches(longest_m, shortest_m, seed):
    """Seamless blotchy noise over the soil tile with every value 0..1 equally likely (so a threshold is a share
    of the area), made of wavelengths between the two given, the long ones strongest."""
    rng = np.random.default_rng(seed)
    f = np.fft.fftfreq(SOIL_PX, d=SOIL_M / SOIL_PX)
    radius = np.hypot(*np.meshgrid(f, f))
    keep = (radius >= 1.0 / longest_m) & (radius <= 1.0 / shortest_m)
    spectrum = np.fft.fft2(rng.standard_normal((SOIL_PX, SOIL_PX))) * np.where(keep, 1.0 / np.maximum(radius, 1e-9) ** 1.4, 0.0)
    flat = np.fft.ifft2(spectrum).real.ravel()
    rank = np.empty(flat.size, np.float32)
    rank[flat.argsort()] = np.linspace(0.0, 1.0, flat.size, dtype=np.float32)
    return rank.reshape(SOIL_PX, SOIL_PX)


def smoothstep(lo, hi, x):
    t = np.clip((x - lo) / (hi - lo), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def over(base, top, mask):
    """``top`` over ``base`` where ``mask`` says so, the edge following the two reliefs (hs.mix_layers): where the
    top soil stands higher it shows first. Heights are metres about each soil's mean."""
    delta = np.clip((top["height"] - base["height"]) / SOIL_HEIGHT_RANGE_M, -1.0, 1.0) * SOIL_HEIGHT_BLEND
    spread = mask * (1.0 + 2.0 * SOIL_HEIGHT_BLEND) - SOIL_HEIGHT_BLEND
    k = smoothstep(0.5 - SOIL_SOFTNESS, 0.5 + SOIL_SOFTNESS, spread + delta)
    return {kind: base[kind] * (1.0 - (k if base[kind].ndim == 2 else k[..., None])) + top[kind] * (k if base[kind].ndim == 2 else k[..., None])
            for kind in base}, k


def compose_soil(cache, out, name):
    """The yard's soil as one tile: the maps into ``out``, and what ground.json says of it."""
    def soil(spec, **how):
        asset, metres, relief, tint = spec
        maps = laid(scan(cache, asset), metres, **how)
        maps["albedo"] = maps["albedo"] * np.asarray(tint, np.float32)
        maps["height"] = (maps["height"] - maps["height"].mean()) * relief
        maps["ao"] = open_ground(maps["ao"], SOIL_M / SOIL_PX)
        return maps
    earth, _ = over(soil(SOIL_EARTH), soil(SOIL_EARTH, quarter_turns=1, shift=(0.37, 0.61)),
                    smoothstep(0.35, 0.65, patches(*SOIL_RETILE_M, seed=11)))
    reach = smoothstep(1.0 - SOIL_STONY_SHARE - 0.12, 1.0 - SOIL_STONY_SHARE + 0.12, patches(*SOIL_PATCH_M, seed=8)) * SOIL_STONY_FULL
    mixed, share = over(earth, soil(SOIL_STONY, quarter_turns=0, shift=(0.21, 0.43)), reach)
    low, high = np.percentile(mixed["height"], (0.05, 99.95))      # a few lone peaks would cost the whole range
    height = np.clip((mixed["height"] - low) / (high - low), 0.0, 1.0)
    colour = np.clip(mixed["albedo"], 0.0, 1.0)
    colour = np.where(colour <= 0.0031308, colour * 12.92, 1.055 * colour ** (1.0 / 2.4) - 0.055)
    xy = np.clip(mixed["normal"], -1.0, 1.0)
    z = np.sqrt(np.clip(1.0 - (xy ** 2).sum(-1), 0.0, 1.0))
    normal = np.concatenate([xy * 0.5 + 0.5, z[..., None]], -1)
    def save(kind, a, quality):
        img = Image.fromarray(np.uint8(np.clip(a, 0.0, 1.0) * 255.0 + 0.5))
        img.save(os.path.join(out, "%s_%s.jpg" % (name, kind)), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
    save("albedo", colour, 88)
    save("normal", normal, 84)
    save("roughness", mixed["roughness"], 84)
    save("ao", mixed["ao"], 84)
    save("height", height, 84)
    print("%s: %s under %s, %.1f m per repeat, %d px, relief %.1f cm, stony over %.0f %% of it"
          % (name, SOIL_EARTH[0], SOIL_STONY[0], SOIL_M, SOIL_PX, (high - low) * 100.0, share.mean() * 100.0))
    return {"source": ["https://polyhaven.com/a/" + SOIL_EARTH[0], "https://polyhaven.com/a/" + SOIL_STONY[0]], "license": "CC0",
            "metres": [SOIL_M, SOIL_M], "relief": round(float(high - low), 4)}


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder; the maps go into its textures/homestead")
    ap.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "homestead_ground"), help="where the downloads are kept")
    args = ap.parse_args(argv)
    out = os.path.join(args.assets, "textures", "homestead")
    os.makedirs(out, exist_ok=True)
    report = {}
    for name, asset in SETS.items():
        folder = os.path.join(args.cache, asset)
        fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
        fetch("https://api.polyhaven.com/info/" + asset, os.path.join(folder, "info.json"))
        with open(os.path.join(folder, "files.json")) as f:
            files = json.load(f)
        with open(os.path.join(folder, "info.json")) as f:
            info = json.load(f)
        metres = [round(d / 1000.0, 2) for d in info.get("dimensions", [2000, 2000])[:2]]
        for kind, key, quality in MAPS:
            url = files[key]["2k"]["jpg"]["url"]
            src = os.path.join(folder, os.path.basename(url))
            fetch(url, src)
            img = Image.open(src).convert("RGB" if kind in ("albedo", "normal") else "L")
            if kind == "ao":
                pits = open_ground(np.asarray(img, np.float32) / 255.0, metres[0] / img.size[0])
                img = Image.fromarray(np.uint8(pits * 255.0 + 0.5))
            img.save(os.path.join(out, "%s_%s.jpg" % (name, kind)), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
        report[name] = {"source": "https://polyhaven.com/a/" + asset, "license": "CC0", "metres": metres}
        print("%s: %s, %.2f m per repeat" % (name, asset, metres[0]))
    report["yard_soil"] = compose_soil(args.cache, out, "yard_soil")
    with open(os.path.join(out, "ground.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
