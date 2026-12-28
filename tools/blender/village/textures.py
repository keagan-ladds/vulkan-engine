#!/usr/bin/env python3
"""The village's shared textures: ``textures/village/`` (docs/25-village-kit.md).

    python3 textures.py [--assets DIR] [--cache DIR]

One set for every building, however many there are:

- ``plaster_*``: tiling plaster with the colour taken out of it, so a material's ``baseColor`` paints the wall
  (``wall_material``): a house in another colour costs a material file and no texture.
- ``brick_*``: what shows where the plaster has come off (``standard_building.frag``), with its height map.
- ``wall_mask``: R breaks up the painted edges, G varies the colour slowly.
- ``iron_*``, ``rust_*``: flat galvanised iron and the rust under it (``iron_material``), for sheets whose waves are
  modelled. How far a sheet has rusted is its vertex paint.
- ``trim_*``: the trim sheet: bands that repeat along U and lie side by side along V (``TRIM``), for timber,
  concrete and steel. ``trim_uv`` places a piece on its band.

Plaster, brick, iron and rust are Poly Haven scans (CC0), fetched into the cache folder; the trim sheet's bands are cut from
the outpost kit's textures. Needs numpy and Pillow, no Blender.
"""
import argparse
import json
import os
import urllib.request

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.abspath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
CACHE = os.path.join(os.path.expanduser("~"), ".cache", "vulkan-engine", "village")

SIZE = 2048             # px of every colour, normal and ORM map
WALL_M = 2.0            # metres one repeat of the plaster covers
BRICK_M = 2.0           # ... and of the brick
IRON_SIZE = 1024        # px of the iron and rust maps
IRON_M, RUST_M = 1.4, 1.1   # metres one repeat of the iron covers, and of the rust
TRIM_M = 4.0            # metres the trim sheet covers, along U and along V
TRIM_EDGE_M = 0.02      # kept clear at a band's edges, where the smaller mip levels mix it with its neighbour
#: band -> (metres across, source texture of the outpost kit, grain runs up the source, linear tint). Top to bottom.
TRIM = {
    "planks": (1.0, "planks", True, (1.75, 1.7, 1.6)),
    "painted": (0.75, "planks_blue", True, (0.75, 1.25, 1.1)),
    "beam": (0.5, "timber", True, (1.75, 1.95, 2.0)),
    "concrete": (0.75, "concrete", False, (1.0, 0.95, 0.86)),
    "steel": (0.5, "painted_metal", False, (1.5, 1.25, 1.2)),
    "rust": (0.5, "rust", False, (0.8, 0.8, 0.8)),
}
SCANS = {"plaster": "yellow_plaster", "brick": "large_red_bricks", "iron": "rusty_metal_sheet", "rust": "rust_coarse_01"}


def linear(a):
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)


def srgb(a):
    return np.where(a <= 0.0031308, a * 12.92, 1.055 * np.clip(a, 0, None) ** (1 / 2.4) - 0.055)


def load(path, size=None):
    image = Image.open(path).convert("RGB")
    if size:
        image = image.resize((size, size), Image.LANCZOS)
    return np.asarray(image, np.float32) / 255


def save(path, a):
    Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path, **({} if path.endswith(".png") else {"quality": 92}))


def fetch(cache, asset, kind):
    """The 2k map ``kind`` of a Poly Haven texture, downloaded once. Returns its path."""
    path = os.path.join(cache, f"{asset}_{kind}.jpg")
    if not os.path.exists(path):
        os.makedirs(cache, exist_ok=True)

        def get(url):
            return urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "asset-fetcher/1.0"}), timeout=120).read()

        data = get(json.loads(get(f"https://api.polyhaven.com/files/{asset}"))[kind]["2k"]["jpg"]["url"])
        with open(path, "wb") as f:
            f.write(data)
    return path


def walls(out, cache):
    # The scans' own colour: the plaster's hue goes (baseColor brings the wall's), the brick's is pulled to sun-dried clay.
    for name, keep, mean, contrast in (("plaster", 0.12, (0.62, 0.61, 0.59), 1.35), ("brick", 0.35, (0.185, 0.092, 0.043), 0.8)):
        a = linear(load(fetch(cache, SCANS[name], "Diffuse")))
        grey = a.mean(2, keepdims=True)
        a = a / a.mean((0, 1)) * keep + grey / grey.mean() * (1 - keep)
        a = a * (np.clip(grey / grey.mean(), 0.05, None) ** (contrast - 1))       # (stains and scuffs of a pale scan brought out)
        save(os.path.join(out, name + "_albedo.jpg"), srgb(a / a.mean() * np.array(mean).mean() * np.array(mean) / np.mean(mean)))
        save(os.path.join(out, name + "_normal.jpg"), load(fetch(cache, SCANS[name], "nor_gl")))
        save(os.path.join(out, name + "_orm.jpg"), load(fetch(cache, SCANS[name], "arm")) * np.array([1, 1, 0]))
    height = load(fetch(cache, SCANS["brick"], "Displacement"))[..., 0]
    low, high = np.percentile(height, (1, 99))
    save(os.path.join(out, "brick_height.jpg"), (height - low) / (high - low))


def iron(out, cache):
    # Galvanised iron without the scan's own rust (the layer below brings that) and the rust, each at the mean colour,
    # roughness and metalness of the homestead's baked roof.
    for name, keep, mean, contrast, rough, metal in (("iron", 0.03, (0.255, 0.264, 0.264), 0.8, 0.64, 0.82),
                                                     ("rust", 1.0, (0.125, 0.052, 0.025), 1.0, 0.88, 0.0)):
        a = linear(load(fetch(cache, SCANS[name], "Diffuse"), IRON_SIZE))
        grey = a.mean(2, keepdims=True)
        a = a / a.mean((0, 1)) * keep + grey / grey.mean() * (1 - keep)
        a = a * (np.clip(grey / grey.mean(), 0.05, None) ** (contrast - 1))
        save(os.path.join(out, name + "_albedo.jpg"), srgb(a / a.mean((0, 1)) * np.array(mean)))
        save(os.path.join(out, name + "_normal.jpg"), load(fetch(cache, SCANS[name], "nor_gl"), IRON_SIZE))
        arm = load(fetch(cache, SCANS[name], "arm"), IRON_SIZE)
        save(os.path.join(out, name + "_orm.jpg"), np.dstack([arm[..., 0], arm[..., 1] / arm[..., 1].mean() * rough, np.full(arm.shape[:2], metal)]))


def mask(out, n=1024):
    """Tiling noise (a spectrum with random phases wraps by itself), evened out so every value is as common."""
    rng = np.random.default_rng(3)
    f = np.hypot(*np.meshgrid(np.fft.fftfreq(n) * n, np.fft.fftfreq(n) * n))
    f[0, 0] = 1

    def noise(slope, low, high):
        band = np.where((f >= low) & (f <= high), f ** -slope, 0)
        a = np.real(np.fft.ifft2(np.fft.fft2(rng.standard_normal((n, n))) * band)).ravel()
        even = np.empty(n * n)
        even[a.argsort()] = np.linspace(0, 1, n * n)
        return even.reshape(n, n)

    save(os.path.join(out, "wall_mask.png"), np.dstack([noise(1.7, 3, 300), noise(1.6, 1, 24), np.zeros((n, n))]))


def trim(out, kit):
    px = SIZE / TRIM_M
    sheets = {"albedo": [], "normal": [], "orm": []}
    for metres, source, turn, tint in TRIM.values():
        rows = int(round(metres * px))
        for kind, bands in sheets.items():
            path = os.path.join(kit, f"{source}_{kind}.jpg")
            if os.path.exists(path):
                a = load(path, SIZE // 2)
            else:  # (the kit's rust is a colour only: flat, rough, a little metal)
                a = np.full((SIZE // 2, SIZE // 2, 3), (0.5, 0.5, 1.0) if kind == "normal" else (1.0, 0.8, 0.35), np.float32)
            if turn:  # the grain along U: the picture a quarter turn, and the normals in it too
                a = np.rot90(a)
                if kind == "normal":
                    a = np.dstack([1 - a[..., 1], a[..., 0], a[..., 2]])
            if kind == "albedo":
                a = srgb(np.clip(linear(a) * np.array(tint), 0, 0.9))
            bands.append(np.tile(a, (1, 2, 1))[:rows])
    for kind, bands in sheets.items():
        save(os.path.join(out, f"trim_{kind}.jpg"), np.concatenate(bands))


def trim_uv(band, along, across):
    """Texture coordinates (Blender's: V up) of a point ``along`` metres along the grain and ``across`` metres into ``band``."""
    top = 0.0
    for name, spec in TRIM.items():
        if name == band:
            across = min(max(across, TRIM_EDGE_M), spec[0] - TRIM_EDGE_M)
            return along / TRIM_M, 1.0 - (top + across) / TRIM_M
        top += spec[0]
    raise KeyError(band)


def set_of(name):
    path = "textures/village/" + name
    return {"albedo": path + "_albedo.jpg", "normal": path + "_normal.jpg", "metallicRoughness": path + "_orm.jpg", "occlusion": path + "_orm.jpg"}


MASK = {"slot": 8, "path": "textures/village/wall_mask.png", "srgb": False}
DIRT = [0.23, 0.13, 0.07, 0.95]     # the red dust of the road, linear, and its roughness


UNDERCOAT = [0.145, 0.111, 0.078, 0.92]     # the grey render under a coat of paint


def wall_material(colour, dirt=DIRT, cover=1):
    """Plaster painted ``colour`` (linear, over a plaster of about 0.6) on brick. UVs in metres. dirt: what the paint's
    red channel shows: dust, or the UNDERCOAT where the colour has flaked. cover: how much of the plaster it hides."""
    return {"version": 1, "fragmentShader": "standard_building.frag", **set_of("plaster"), "baseColor": [*colour, 1.0], "roughness": 1.0,
            "metallic": 0.0, "normalStrength": 1.6, "uvScale": [1 / WALL_M, 1 / WALL_M], "height": "textures/village/brick_height.jpg",
            "parallaxDepth": 0.045, "parallaxShadow": 1.0,
            "textures": [{"slot": 5, "path": "textures/village/brick_albedo.jpg", "srgb": True},
                         {"slot": 6, "path": "textures/village/brick_normal.jpg", "srgb": False},
                         {"slot": 7, "path": "textures/village/brick_orm.jpg", "srgb": False}, MASK],
            "params": [{"slot": 4, "value": [cover, 1, 1, 0.6]}, {"slot": 5, "value": dirt}, {"slot": 6, "value": [1 / BRICK_M, 1 / BRICK_M, 0.018, 1]},
                       {"slot": 7, "value": [0.7, 7, 0.65, 0.2]}, {"slot": 8, "value": [0.34, 0.19, 0, 0]}]}


def trim_material(tint=(1.0, 1.0, 1.0)):
    """Timber, concrete and steel off the trim sheet, in another tone with ``tint`` (linear). UVs from ``trim_uv``."""
    return {"version": 1, "fragmentShader": "standard_building.frag", **set_of("trim"), "baseColor": [*tint, 1.0], "roughness": 1.0, "metallic": 1.0, "normalStrength": 1.0,
            "textures": [MASK], "params": [{"slot": 4, "value": [1, 0, 1, 0.6]}, {"slot": 5, "value": DIRT},
                                           {"slot": 7, "value": [2.8, 3, 0.65, 0.2]}, {"slot": 8, "value": [0.18, 0.31, 0, 0]}]}


def iron_material():
    """Galvanised iron, rust where the paint says it is worn (G). UVs in metres; for sheets with modelled waves."""
    return {"version": 1, "fragmentShader": "standard_building.frag", **set_of("iron"), "roughness": 1.0, "metallic": 1.0, "normalStrength": 1.0,
            "uvScale": [1 / IRON_M, 1 / IRON_M],
            "textures": [{"slot": 5, "path": "textures/village/rust_albedo.jpg", "srgb": True},
                         {"slot": 6, "path": "textures/village/rust_normal.jpg", "srgb": False},
                         {"slot": 7, "path": "textures/village/rust_orm.jpg", "srgb": False}, MASK],
            "params": [{"slot": 4, "value": [1, 1, 1, 0.5]}, {"slot": 5, "value": DIRT}, {"slot": 6, "value": [1 / RUST_M, 1 / RUST_M, 0, 1]},
                       {"slot": 7, "value": [1.3, 3.5, 0.65, 0.2]}, {"slot": 8, "value": [0.22, 0.4, 0, 0]}]}


def roof_material(source, tint):
    """One of the outpost kit's corrugated irons in another tone (its material file, its textures)."""
    with open(os.path.join(ASSETS, "materials", source + ".material")) as f:
        return {**json.load(f), "baseColor": [*tint, 1.0]}


#: material file -> its content: the wall colours are the village's palette (add a line for another)
MATERIALS = {
    "village_wall_ochre": wall_material((0.66, 0.3, 0.085)),
    "village_wall_turquoise": wall_material((0.09, 0.36, 0.33)),
    "village_wall_lime": wall_material((0.9, 0.82, 0.68)),
    "village_wall_marigold": wall_material((0.458, 0.213, 0.064), UNDERCOAT, 0.8),
    "village_wall_sand": wall_material((0.4, 0.247, 0.124)),
    "village_wall_sage": wall_material((0.394, 0.537, 0.46)),
    "village_wall_earth": wall_material((0.408, 0.22, 0.109)),
    "village_trim": trim_material(),
    "village_trim_soot": trim_material((0.5, 0.45, 0.45)),
    "village_trim_dark": trim_material((0.68, 0.61, 0.6)),
    "village_trim_warm": trim_material((0.93, 0.8, 0.7)),
    "village_trim_pale": trim_material((1.24, 1.32, 1.5)),
    "village_iron": iron_material(),
    "village_roof_rust": roof_material("outpost_tin_rust", (2.3, 1.75, 1.3)),
    "village_roof_iron": roof_material("outpost_tin", (1.1, 1.12, 1.15)),
}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder")
    ap.add_argument("--cache", default=CACHE, help="where the downloaded scans are kept")
    ap.add_argument("--materials-only", action="store_true", help="write the material files, not the textures")
    args = ap.parse_args(argv)
    out = os.path.join(args.assets, "textures", "village")
    folder = os.path.join(args.assets, "materials", "village")
    os.makedirs(out, exist_ok=True)
    os.makedirs(folder, exist_ok=True)
    if not args.materials_only:
        walls(out, args.cache)
        iron(out, args.cache)
        mask(out)
        trim(out, os.path.join(ASSETS, "textures", "outpost"))
    for name, material in MATERIALS.items():
        with open(os.path.join(folder, name + ".material"), "w") as f:
            json.dump(material, f, indent=2)
            f.write("\n")
    print(f"{len(MATERIALS)} materials, textures in {out}")


if __name__ == "__main__":
    main()
