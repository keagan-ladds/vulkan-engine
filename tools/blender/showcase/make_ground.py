"""Showcase ground: photographed CC0 terrain materials from Poly Haven.

    pip install pillow
    python3 tools/blender/showcase/make_ground.py [--cache <dir>]

Writes sandbox/assets/textures/showcase/<name>_albedo.jpg, _normal.jpg (OpenGL,
+Y up), _roughness.jpg and _ao.jpg at 2K, the four maps a terrain layer takes
(ve::TerrainMaterial), and ground.json: metres one repeat covers, for
make_scene.py. Sources are cached (default ~/.cache/showcase_assets).
"""

import argparse
import json
import os
import shutil
import urllib.request

from PIL import Image

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
OUT = os.path.join(ROOT, "sandbox", "assets", "textures", "showcase")
AGENT = {"User-Agent": "showcase-assets"}

# name: Poly Haven texture (the Namaqualand sets match the scanned boulders and cliffs)
SETS = {
    "dry_grass": "grass_ground",                 # the plain: dead grass turf under the standing grass
    "laterite": "red_laterite_soil_stones",      # bare patches: red laterite with stones
    "red_earth": "red_mud_stones",               # hard-packed red earth: the yard
    "dirt_road": "red_dirt_mud_01",              # the track
    "dry_ground": "dry_ground_rocks",            # cracked, stony ground around the rocks
    "rock_face": "rock_face",                    # steep ground: weathered granite
}
MAPS = (("albedo", "Diffuse", 88), ("normal", "nor_gl", 84), ("roughness", "Rough", 84), ("ao", "AO", 84), ("height", "Displacement", 84))


def fetch(url, path):
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=120) as response, open(path + ".part", "wb") as f:
        shutil.copyfileobj(response, f)
    os.replace(path + ".part", path)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".cache", "showcase_assets"))
    args = parser.parse_args()
    os.makedirs(OUT, exist_ok=True)
    report = {}
    for name, asset in SETS.items():
        folder = os.path.join(args.cache, "textures", asset)
        fetch("https://api.polyhaven.com/files/" + asset, os.path.join(folder, "files.json"))
        fetch("https://api.polyhaven.com/info/" + asset, os.path.join(folder, "info.json"))
        with open(os.path.join(folder, "files.json")) as f:
            files = json.load(f)
        with open(os.path.join(folder, "info.json")) as f:
            info = json.load(f)
        for kind, key, quality in MAPS:
            url = files[key]["2k"]["jpg"]["url"]
            src = os.path.join(folder, os.path.basename(url))
            fetch(url, src)
            img = Image.open(src).convert("RGB" if kind in ("albedo", "normal") else "L")
            img.save(os.path.join(OUT, f"{name}_{kind}.jpg"), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
        metres = [round(d / 1000.0, 2) for d in info.get("dimensions", [2000, 2000])[:2]]
        report[name] = {"source": f"https://polyhaven.com/a/{asset}", "license": "CC0", "metres": metres}
        print(f"  {name}: {asset}, {metres[0]} m per repeat")
    with open(os.path.join(OUT, "ground.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    main()
