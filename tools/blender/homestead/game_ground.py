"""The homestead yard's ground in the sandbox: the look-dev's soil scans as terrain materials.

    python3 game_ground.py [--assets DIR] [--cache DIR]

Writes ``<assets>/textures/homestead/<name>_albedo.jpg``, ``_normal.jpg`` (OpenGL, +Y up), ``_roughness.jpg``,
``_ao.jpg`` and ``_height.jpg`` at 2K, the maps a terrain layer takes (ve::TerrainMaterial), and ``ground.json``
(source, licence and the metres one repeat covers; ``game_scene.py`` reads it). The scans are Poly Haven's
(CC0), the ones ``environment.py`` lays in the yard; the compacted red earth under the dust is the showcase's
``dirt_road`` (red_dirt_mud_01), which is in the sandbox already. Needs Pillow, no Blender.
"""
import argparse
import json
import os
import shutil
import urllib.request

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
AGENT = {"User-Agent": "asset-fetcher/1.0"}

# name: Poly Haven texture
SETS = {
    "yard_dust": "sandy_gravel_02",     # the loose, gravelly dust of the swept yard (environment.py: DUST_TINT)
}
MAPS = (("albedo", "Diffuse", 88), ("normal", "nor_gl", 84), ("roughness", "Rough", 84), ("ao", "AO", 84), ("height", "Displacement", 84))


def fetch(url, path):
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with urllib.request.urlopen(urllib.request.Request(url, headers=AGENT), timeout=120) as response, open(path + ".part", "wb") as f:
        shutil.copyfileobj(response, f)
    os.replace(path + ".part", path)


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
        for kind, key, quality in MAPS:
            url = files[key]["2k"]["jpg"]["url"]
            src = os.path.join(folder, os.path.basename(url))
            fetch(url, src)
            img = Image.open(src).convert("RGB" if kind in ("albedo", "normal") else "L")
            img.save(os.path.join(out, "%s_%s.jpg" % (name, kind)), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
        metres = [round(d / 1000.0, 2) for d in info.get("dimensions", [2000, 2000])[:2]]
        report[name] = {"source": "https://polyhaven.com/a/" + asset, "license": "CC0", "metres": metres}
        print("%s: %s, %.2f m per repeat" % (name, asset, metres[0]))
    with open(os.path.join(out, "ground.json"), "w") as f:
        json.dump(report, f, indent=2)
        f.write("\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
