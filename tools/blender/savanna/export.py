#!/usr/bin/env python3
"""The savanna plants and grasses as game models for the sandbox (no Blender needed: numpy and Pillow).

    python3 export.py [names ...] [--assets DIR] [--no-textures] [--keep-cards]

The plants of ``flora.py`` go out through the jungle's exporter (``../jungle/export.py``, which says what a
model holds): ``models/savanna/<name>.gltf`` with its variants and three levels of detail each, a stump
for the trees, materials in ``materials/savanna`` and the three atlases and the bark photos in
``textures/savanna``.

The grasses of ``grasses.py`` are written for a ``GrassLayer``: ``models/savanna/grass_<name>.gltf``, one
tuft standing on the origin as ``<Name>_LOD0`` / ``_LOD1`` / ``_LOD2`` (the engine scales level 0 to the
layer's heights). The grass shader reads only the base colour and its alpha, so the grass atlas's baked
occlusion is multiplied into its albedo, ``textures/savanna/savanna_grass_tufts.png``, which a layer names
as its ``texture``; the atlas's normal and occlusion maps are not shipped.

The rocks of ``rocks.py`` (a kind name, or ``rocks`` for all) become ``models/savanna/rock_<kind>.gltf``:
each scanned piece a variant, ``<Piece>_LOD0`` / ``_LOD1`` / ``_LOD2`` and ``_COL`` for the kinds that collide,
standing on the origin, with tangents (the frame the normal map was baked in). Each scan gets one material,
``materials/savanna/savanna_rock_<scan>.material``, with the scan's colour and occlusion/roughness maps and the
normal map baked onto the game mesh, at the kind's texture size, in ``textures/savanna``.

Run ``atlas.py`` and ``sprays.py`` first: the atlases are read from ``.cache/textures``; and ``rocks.py`` for
the rocks.
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "jungle"))

import importlib.util  # noqa: E402

import flora  # noqa: E402,F401  (the savanna's species, barks and atlases)
import grasses  # noqa: E402
import plants  # noqa: E402
import rocks  # noqa: E402
import treegen  # noqa: E402

# the jungle's exporter, now writing the savanna set (loaded by path: this file has the same name)
_spec = importlib.util.spec_from_file_location("jungle_export", os.path.join(HERE, "..", "jungle", "export.py"))
jx = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(jx)

#: light through a leaf in the engine: (share, tint), per atlas
jx.LEAF_THROUGH.update({"thicket": (0.7, (1.0, 0.97, 0.5)), "thorn": (0.45, (0.95, 1.0, 0.55)), "camp": (0.75, (1.0, 0.95, 0.5)), "broad": (0.4, (0.95, 1.0, 0.55)), "grass": (0.5, (1.0, 0.95, 0.6))})
jx.LEAF_PAINT["thicket"] = 0.3      # (its clump textures are shaded inside already: with all of the paint too it is black)
jx.NO_STUMP |= {"termite_mound"}

GRASS_TEXTURE = "savanna_grass_tufts.png"
#: leaf atlas -> the game texture its grass cards are drawn from (the tall grasses and the forest's have sheets of their own)
GRASS_TEXTURES = {"grass": GRASS_TEXTURE, "tall": "savanna_grass_tall.png", "forest": "savanna_grass_forest.png"}


def write_grass_texture(assets, atlas="grass"):
    """Grass atlas ``atlas``'s albedo times its baked occlusion (the grass shader has no occlusion map)."""
    src = os.path.join(plants.lv.DEFAULT_OUT, f"{plants.lv.SET}_{atlas}_")
    name = GRASS_TEXTURES[atlas]
    albedo = np.asarray(Image.open(src + "albedo.png").convert("RGBA"), dtype=np.float32)
    ao = np.asarray(Image.open(src + "orm.png").convert("RGB"), dtype=np.float32)[..., :1] / 255.0
    # the deep parts of a tuft darker, but the cards are lit by the sky as a whole: only a share of the occlusion;
    # and the scans' colour lifted to the straw of the homestead's tufts (sRGB mean about 150 / 125 / 85 where opaque)
    albedo[..., :3] *= grasses.shade_of(ao)
    out = os.path.join(assets, "textures", plants.lv.SET)
    os.makedirs(out, exist_ok=True)
    Image.fromarray(np.clip(albedo + 0.5, 0, 255).astype(np.uint8), "RGBA").save(os.path.join(out, name), optimize=True)
    with open(os.path.join(out, name + ".texture"), "w") as f:      # keeps the cut-out's coverage in the mips
        f.write('{"type": "Color", "alphaCutoff": 0.5}\n')


def write_thicket_atlas():
    """The thicket's leaf atlas (1024 x 512, ``.cache/textures``): two cards, each a round mass of the broad-leaf atlas's
    oval sprays, each shading what lies behind it."""
    S, folder, size = plants.lv.SET, plants.lv.DEFAULT_OUT, 512
    rng = np.random.default_rng(7)
    sheets = [np.asarray(Image.open(os.path.join(folder, f"{S}_broad_{m}.png")).convert("RGBA")) for m in ("albedo", "normal")]
    sprays = []
    for name in ("spray_oval_a", "spray_oval_b"):
        u0, v0, u1, v1 = plants.sprites()[name]["uv"]
        h, w = sheets[0].shape[:2]
        sprays.append([Image.fromarray(s[round((1 - v1) * h):round((1 - v0) * h), round(u0 * w):round(u1 * w)]) for s in sheets])
    sheet = {"albedo": Image.new("RGBA", (2 * size, size)), "normal": Image.new("RGB", (2 * size, size)), "orm": Image.new("RGB", (2 * size, size))}
    for card in range(2):
        colour, normal = np.zeros((size, size, 3), np.float32) + (34, 42, 18), np.zeros((size, size, 3), np.float32) + (0, 0, 1)
        alpha, light = np.zeros((size, size, 1), np.float32), np.zeros((size, size, 1), np.float32) + 0.35
        count = 40
        for k in range(count):
            t = k / (count - 1)                      # back to front, rim to middle
            angle, px = rng.uniform(0, 360), int(rng.uniform(230, 330))
            reach = (0.5 * size - 4) * (1 - 0.95 * t ** 0.8) * rng.uniform(0.55, 1.0)     # how far out its tip is (ragged: the outline must not blur to a disc)
            a, n = (np.asarray(im.resize((px, px), Image.LANCZOS).rotate(angle, expand=True, resample=Image.BICUBIC), np.float32) for im in sprays[k % 2])
            c, s = np.cos(np.radians(angle)), np.sin(np.radians(angle))
            n = n[..., :3] / 127.5 - 1               # (OpenGL normals; the sprite is turned anticlockwise)
            n = np.stack([c * n[..., 0] - s * n[..., 1], s * n[..., 0] + c * n[..., 1], n[..., 2]], -1)
            # The sprite's foot is at its bottom: after the turn its tip points to (-sin, cos).
            mx, my = 0.5 * size - s * (reach - 0.5 * px), 0.5 * size - c * (reach - 0.5 * px)
            y0, x0 = int(my - a.shape[0] / 2), int(mx - a.shape[1] / 2)
            ys, xs = np.arange(a.shape[0]) + y0, np.arange(a.shape[1]) + x0
            ok_y, ok_x = (ys >= 0) & (ys < size), (xs >= 0) & (xs < size)
            at, own = np.ix_(ys[ok_y], xs[ok_x]), np.ix_(ok_y, ok_x)
            cover = np.clip(a[own][..., 3:] / 255 * 1.6 - 0.2, 0, 1)
            # (A wide shadow: what separates the sprays when the leaves are too small to see.)
            shadow = np.asarray(Image.fromarray(np.clip(a[..., 3], 0, 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(12)), np.float32)[own][..., None] / 255
            light[at] = (light[at] * (1 - 0.75 * shadow)) * (1 - cover) + rng.uniform(0.35, 1.0) * cover
            colour[at] = colour[at] * (1 - cover) + a[own][..., :3] * rng.uniform(0.85, 1.12) * cover
            normal[at] = normal[at] * (1 - cover) + n[own] * cover
            alpha[at] = np.maximum(alpha[at], cover)
        # Tufts a hand or two across, lit and shaded, and an outline as ragged: the card is 25 pixels wide where it is mostly
        # seen, and without them its mips are a flat disc.
        def tufts(cells):
            grid = Image.fromarray((rng.random((cells, cells)) * 255).astype(np.uint8)).resize((size, size), Image.BICUBIC)
            return np.asarray(grid, np.float32)[..., None] / 255
        lit = np.clip(0.5 + 1.5 * (0.6 * tufts(9) + 0.4 * tufts(17) - 0.5), 0, 1)
        light *= 0.35 + 0.95 * lit
        yy, xx = np.mgrid[:size, :size] / (0.5 * size) - 1
        alpha *= np.clip((0.42 + 0.95 * (0.65 * tufts(8) + 0.35 * tufts(16)) - np.hypot(xx, yy)[..., None]) * 24, 0, 1)
        normal /= np.maximum(np.linalg.norm(normal, axis=-1, keepdims=True), 1e-6)
        box = (card * size, 0)
        # (Where nothing is, the mean leaf colour: it is what the edges blend to in the mips.)
        mean = (colour * light * alpha).sum((0, 1)) / alpha.sum()
        rgb = colour * (0.25 + 1.15 * light) * (alpha > 0.02) + mean * (alpha <= 0.02)
        sheet["albedo"].paste(Image.fromarray(np.clip(np.concatenate([rgb, alpha * 255], -1), 0, 255).astype(np.uint8), "RGBA"), box)
        sheet["normal"].paste(Image.fromarray(np.clip(normal * 127.5 + 128, 0, 255).astype(np.uint8)), box)
        orm = np.concatenate([light * 255, np.full_like(light, 178), np.zeros_like(light)], -1)
        sheet["orm"].paste(Image.fromarray(np.clip(orm, 0, 255).astype(np.uint8)), box)
    for key, im in sheet.items():
        im.save(os.path.join(folder, f"{S}_thicket_{key}.png"))


def write_leafage(assets):
    """What a thicket's opaque heart is covered with (the ``leafage`` group): the thicket's cards laid over one another as a
    512 px tile of 1.6 m; and its material."""
    S = plants.lv.SET
    rng = np.random.default_rng(5)
    sheet = Image.open(os.path.join(plants.lv.DEFAULT_OUT, f"{S}_thicket_albedo.png"))
    size = 512
    tile = np.zeros((size, size, 3), np.float32)
    for k in range(40):
        px = int(rng.uniform(260, 340))
        card = sheet.crop((k % 2 * 512, 0, k % 2 * 512 + 512, 512)).resize((px, px), Image.LANCZOS).rotate(rng.uniform(0, 360), expand=True, resample=Image.BICUBIC)
        a = np.asarray(card, np.float32)
        at = np.ix_((np.arange(a.shape[0]) + rng.integers(size)) % size, (np.arange(a.shape[1]) + rng.integers(size)) % size)
        tile[at] = tile[at] * (1 - a[..., 3:] / 255) + a[..., :3] * (a[..., 3:] / 255)
    Image.fromarray(np.clip(tile, 0, 255).astype(np.uint8)).save(os.path.join(assets, "textures", S, f"{S}_leafage_albedo.jpg"), quality=86)
    with open(os.path.join(assets, "materials", S, f"{S}_leafage.material"), "w") as f:
        json.dump({"version": 1, "mode": "Opaque", "albedo": f"textures/{S}/{S}_leafage_albedo.jpg", "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 0.9,
                   "metallic": 0.0, "vertexColorWeight": 1.0}, f, indent=2)
        f.write("\n")


def write_grass_material(assets):
    """The grass materials: ``savanna_leaf_grass.material``, ``savanna_leaf_tall.material`` and ``savanna_leaf_forest.material``, the cards' cut-out
    textures alone (all the grass shader reads), and ``savanna_grass_far.material`` for the far blades, which have no texture: their colour is in their
    vertices, and nothing of them is cut out."""
    S = plants.lv.SET
    folder = os.path.join(assets, "materials", S)
    os.makedirs(folder, exist_ok=True)
    mats = [(f"{S}_leaf_{atlas}", {"version": 1, "mode": "Cutout", "albedo": f"textures/{S}/{texture}", "alphaCutoff": 0.5,
                                   "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0, "vertexColorWeight": 1.0})
            for atlas, texture in GRASS_TEXTURES.items()]
    far = {"version": 1, "mode": "Opaque", "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0, "vertexColorWeight": 1.0}
    for name, data in mats + [(f"{S}_{grasses.FAR}", far)]:
        with open(os.path.join(folder, f"{name}.material"), "w") as f:
            json.dump(data, f, indent=2)
            f.write("\n")


def _kept_cards(path):
    """Levels 0 and 1 of the grass model at ``path`` as it stands: [{group: MeshBuf}] and, from the game's grass
    texture, the (foot, tip) colours of each card of level 1 (linear RGB) with half that card's width (m)."""
    with open(path) as f:
        doc = json.load(f)
    with open(os.path.join(os.path.dirname(path), doc["buffers"][0]["uri"]), "rb") as f:
        blob = f.read()

    def read(index):
        acc = doc["accessors"][index]
        view = doc["bufferViews"][acc["bufferView"]]
        kind = {5126: np.float32, 5123: np.uint16, 5125: np.uint32, 5121: np.uint8}[acc["componentType"]]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[acc["type"]]
        data = np.frombuffer(blob, kind, acc["count"] * width, view.get("byteOffset", 0) + acc.get("byteOffset", 0))
        return data.reshape(-1, width) if width > 1 else data

    levels = []
    for lod in range(2):
        prim = doc["meshes"][doc["nodes"][lod]["mesh"]]["primitives"][0]
        at = prim["attributes"]
        buf = jx.treegen.MeshBuf()
        buf.p = [tuple(float(x) for x in r) for r in read(at["POSITION"])]
        buf.n = [tuple(float(x) for x in r) for r in read(at["NORMAL"])]
        buf.uv = [tuple(float(x) for x in r) for r in read(at["TEXCOORD_0"])]
        buf.c = [tuple(float(x) for x in r) for r in read(at["COLOR_0"])]
        buf.w = [tuple(float(x) / 255.0 for x in r) for r in read(at["_WIND"])]
        buf.i = [int(x) for x in read(prim["indices"])]
        levels.append({"leaf_grass": buf})
    # level 1 is whole cards of four corners each: a card's cell in the texture is its corners' UVs
    tex = np.asarray(Image.open(os.path.join(os.path.dirname(path), "..", "..", "textures", plants.lv.SET, GRASS_TEXTURE)).convert("RGBA"),
                     dtype=np.float64) / 255.0
    size = tex.shape[0]
    card = levels[1]["leaf_grass"]
    uv, pos = np.array(card.uv), np.array(card.p)
    colours, half = [], 0.0
    seen = set()
    for k in range(0, len(uv), 4):
        u0, v0, u1, v1 = uv[k:k + 4, 0].min(), uv[k:k + 4, 1].min(), uv[k:k + 4, 0].max(), uv[k:k + 4, 1].max()
        if v1 - v0 < 0.02 or (round(u0, 3), round(v0, 3)) in seen:      # (the lawn's flat card, or a card used twice)
            continue
        seen.add((round(u0, 3), round(v0, 3)))
        colours.append(grasses.cell_colours(tex[int(v0 * size):int(v1 * size), int(u0 * size):int(u1 * size)]))
        low = pos[k:k + 4][pos[k:k + 4, 1] < pos[k:k + 4, 1].mean()]
        half = max(half, 0.5 * float(np.linalg.norm(low[0] - low[-1])))
    return levels, colours, half


def export_grass(name, assets, keep_cards=False):
    """Writes models/savanna/grass_<name>.gltf. Returns the triangles of its levels.

    keep_cards: levels 0 and 1 stay as the model on disk has them (their cards match the grass texture on disk);
    only the far levels are made, coloured from that texture.
    """
    g = jx.Writer()
    node = jx.camel(name)
    counts = []
    folder = os.path.join(assets, "models", plants.lv.SET)
    kept = _kept_cards(os.path.join(folder, f"grass_{name}.gltf")) if keep_cards else None
    for lod in range(grasses.LODS):
        if kept and lod < 2:
            parts = kept[0][lod]
            triangles = len(parts["leaf_grass"].i) // 3
        else:
            mesh = grasses.build_far(name, lod, kept[1], kept[2]) if kept else grasses.build_mesh(name, lod)
            parts = jx.buffers(mesh)
            triangles = mesh.triangles
        g.node(f"{node}_LOD{lod}", g.mesh(f"{node}_LOD{lod}", parts, {gr: g.group_material(gr) for gr in parts}), (0.0, 0.0, 0.0))
        if grasses.FAR in parts:
            g.materials[g.group_material(grasses.FAR)]["doubleSided"] = True      # a blade is seen from both sides
        counts.append(triangles)
    os.makedirs(folder, exist_ok=True)
    g.write(os.path.join(folder, f"grass_{name}.gltf"))
    return counts


def write_rock_maps(kind, scan, assets):
    """textures/savanna/savanna_rock_<scan>_{albedo,normal,orm}.jpg at the kind's size, and its material."""
    S = plants.lv.SET
    short = scan.replace("namaqualand_", "")
    out = os.path.join(assets, "textures", S)
    os.makedirs(out, exist_ok=True)
    size = (rocks.KINDS[kind].texture,) * 2
    diff, arm = rocks.scan_maps(scan)
    t = os.path.join(out, f"{S}_rock_{short}")
    Image.open(diff).convert("RGB").resize(size, Image.LANCZOS).save(t + "_albedo.jpg", quality=88, optimize=True)
    normal = os.path.join(rocks.OUT, kind, f"{scan}_normal.png")
    Image.open(normal).convert("RGB").resize(size, Image.LANCZOS).save(t + "_normal.jpg", quality=90, subsampling=0, optimize=True)
    a = Image.open(arm).convert("RGB").resize(size, Image.LANCZOS)
    ao, rough, _ = a.split()
    Image.merge("RGB", (ao, rough, Image.new("L", size, 0))).save(t + "_orm.jpg", quality=86, optimize=True)


def write_rock_material(scan, assets):
    S = plants.lv.SET
    short = scan.replace("namaqualand_", "")
    folder = os.path.join(assets, "materials", S)
    os.makedirs(folder, exist_ok=True)
    t = f"textures/{S}/{S}_rock_{short}"
    data = {"version": 1, "mode": "Opaque", "albedo": t + "_albedo.jpg", "normal": t + "_normal.jpg", "metallicRoughness": t + "_orm.jpg",
            "occlusion": t + "_orm.jpg", "baseColor": [1.0, 1.0, 1.0, 1.0], "roughness": 1.0, "metallic": 0.0, "normalStrength": 1.0,
            "vertexColorWeight": 1.0}
    with open(os.path.join(folder, f"{S}_rock_{short}.material"), "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")


class RockWriter(jx.Writer):
    """The jungle's writer with a material per scan."""

    def group_material(self, group):
        if group not in self.mat_index:
            S = plants.lv.SET
            self.materials.append({"name": f"{S}_rock_{group}", "extras": {"material": f"materials/{S}/{S}_rock_{group}.material"}})
            self.mat_index[group] = len(self.materials) - 1
        return self.mat_index[group]


def _rock_buf(path, collider=False):
    d = np.load(path)
    b = treegen.MeshBuf()
    b.p = [tuple(v) for v in d["p"].tolist()]
    b.n = [tuple(v) for v in d["n"].tolist()]
    b.uv = [tuple(v) for v in d["uv"].tolist()]
    b.c = [(1.0, 1.0, 1.0, 1.0)] * len(b.p)
    b.i = d["i"].tolist()
    if not collider:
        b.t = [tuple(v) for v in d["t"].tolist()]
        b.w = [(0.0, 0.0, 0.0, 1.0)] * len(b.p)      # authored: no wind
    return b


def export_rocks(kind, assets, textures=True):
    """Writes models/savanna/rock_<kind>.gltf and its scans' materials and maps. Returns its report rows."""
    folder = os.path.join(rocks.OUT, kind)
    with open(os.path.join(folder, "report.json")) as f:
        rows = json.load(f)
    g = RockWriter()
    for r in rows:
        node = jx.camel(r["variant"])
        short = r["scan"].replace("namaqualand_", "")
        for lod in range(3):
            parts = {short: _rock_buf(os.path.join(folder, f"{r['variant']}_lod{lod}.npz"))}
            g.node(f"{node}_LOD{lod}", g.mesh(f"{node}_LOD{lod}", parts, {short: g.group_material(short)}), (0.0, 0.0, 0.0))
        if r["collider"]:
            col = {"col": _rock_buf(os.path.join(folder, f"{r['variant']}_col.npz"), collider=True)}
            g.node(f"{node}_COL", g.mesh(f"{node}_COL", col, None), (0.0, 0.0, 0.0))
    out = os.path.join(assets, "models", plants.lv.SET)
    os.makedirs(out, exist_ok=True)
    g.write(os.path.join(out, f"rock_{kind}.gltf"))
    for scan in rocks.KINDS[kind].scans:
        write_rock_material(scan, assets)
        if textures:
            write_rock_maps(kind, scan, assets)
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("names", nargs="*", help="species and grasses to export (default: all)")
    ap.add_argument("--assets", default=jx.ASSETS, help="the game's assets folder")
    ap.add_argument("--no-textures", action="store_true", help="models and materials only")
    ap.add_argument("--keep-cards", action="store_true",
                    help="grasses: keep the cards of the models on disk (and their texture), remake only the far levels")
    args = ap.parse_args(argv)
    names = args.names or list(plants.SPECIES) + list(grasses.GRASSES) + ["rocks"]
    if "rocks" in names:
        names = [n for n in names if n != "rocks"] + list(rocks.KINDS)
    rock_names = [n for n in names if n in rocks.KINDS]
    plant_names = [n for n in names if n in plants.SPECIES]
    grass_names = [n for n in names if n in grasses.GRASSES]
    if "thicket" in plant_names and not args.no_textures:
        write_thicket_atlas()
    if plant_names:
        jx.main(plant_names + (["--assets", args.assets]) + (["--no-textures"] if args.no_textures else []))
        if "thicket" in plant_names and not args.no_textures:
            write_leafage(args.assets)
    report_path = os.path.join(args.assets, "models", plants.lv.SET, f"{plants.lv.SET}_grasses.json")
    report = {}
    if os.path.exists(report_path):
        with open(report_path) as f:
            report = json.load(f)
    for name in grass_names:
        counts = export_grass(name, args.assets, args.keep_cards)
        g = grasses.GRASSES[name]
        report[name] = {"triangles": counts, "height": list(g.height), "spacing": g.spacing}
        print(f"grass {name:12s} {' / '.join(str(c) for c in counts)} triangles, {g.height[0]}-{g.height[1]} m", flush=True)
    if grass_names:
        write_grass_material(args.assets)
        if not args.no_textures and not args.keep_cards:
            recs = plants.sprites()
            for atlas in sorted({recs[grasses.GRASSES[n].cards[0]]["atlas"] for n in grass_names}):
                write_grass_texture(args.assets, atlas)
        with open(report_path, "w") as f:
            json.dump(report, f, indent=1)
            f.write("\n")
    if rock_names:
        report_path = os.path.join(args.assets, "models", plants.lv.SET, f"{plants.lv.SET}_rocks.json")
        report = {}
        if os.path.exists(report_path):
            with open(report_path) as f:
                report = json.load(f)
        for kind in rock_names:
            rows = export_rocks(kind, args.assets, not args.no_textures)
            report[kind] = {"texture": rocks.KINDS[kind].texture, "variants": rows}
            print(f"rocks {kind:13s} {len(rows)} variants, " + ", ".join(f"{r['variant']} {r['triangles'][0]}" for r in rows), flush=True)
        with open(report_path, "w") as f:
            json.dump({k: report[k] for k in rocks.KINDS if k in report}, f, indent=1)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
