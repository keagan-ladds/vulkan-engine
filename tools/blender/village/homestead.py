#!/usr/bin/env python3
"""The homestead from the village's shared textures: ``models/village/homestead_*.gltf`` (docs/25-village-kit.md).

    python3 homestead.py [--assets DIR]

The homestead in ``models/homestead`` has its colours baked into atlases of its own (``game_export.py``). This reads
those models and writes the same shapes again for the kit's materials:

- every separate piece (a plank, a brick, a sheet of iron) gets texture coordinates in metres along its own grain, a
  band of the trim sheet or a wall colour, and the nearest of the kit's tints to what it was;
- what the atlas showed of wear becomes vertex paint: where the plaster is off, where the iron has rusted, how shaded
  a place is. So the marks stay where they were, for 4 bytes a vertex in place of the atlases.

Curtains and window glass keep the homestead's small atlas. Needs numpy and Pillow, no Blender.
"""
import argparse
import json
import os

import numpy as np
from PIL import Image

from textures import ASSETS, TRIM, TRIM_EDGE_M, TRIM_M, linear, srgb

FLOOR_Y, DADO_Y = 0.80, 2.27        # the model's height of the room's floor and of the line its two paints meet at
#: what the timber was -> the kit's tint: mean linear colour of the beam band times the material's own
TINTS = {"village_trim": (1.0, 1.0, 1.0), "village_trim_soot": (0.5, 0.45, 0.45), "village_trim_dark": (0.68, 0.61, 0.6),
         "village_trim_warm": (0.93, 0.8, 0.7), "village_trim_pale": (1.24, 1.32, 1.5)}
KINDS = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
#: part -> the homestead's levels of detail it is made from, and the plinth's stones, which are 118,000 triangles close up:
#: the chipped edges of the first level cost more vertices than all else together, and the shared normal maps have chips.
LEVELS, STONES_FROM = {"timber": (1, 2)}, 1
HAND_OVER = (0.2, 0.06, 0.02)       # the size on screen each level of the homestead's gives way to the next at (ModelData.cpp)


def smooth(x, low, high):
    t = np.clip((x - low) / (high - low), 0, 1)
    return t * t * (3 - 2 * t)


class Source:
    """One of the homestead's models: its meshes by name, as arrays."""

    def __init__(self, folder, name):
        with open(os.path.join(folder, name + ".gltf")) as f:
            self.g = json.load(f)
        with open(os.path.join(folder, name + ".bin"), "rb") as f:
            self.data = f.read()

    def read(self, index):
        a = self.g["accessors"][index]
        view = self.g["bufferViews"][a["bufferView"]]
        n = KINDS[a["type"]]
        kind = {5126: "<f4", 5125: "<u4", 5123: "<u2"}[a["componentType"]]
        return np.frombuffer(self.data, kind, a["count"] * n, view.get("byteOffset", 0) + a.get("byteOffset", 0)).reshape(-1, n)

    def node(self, name):
        """The primitives of that node: (material name or None, positions, normals, atlas UVs or None, triangles)."""
        mesh = next((self.g["meshes"][n["mesh"]] for n in self.g["nodes"] if n["name"] == name), None)
        for p in mesh["primitives"] if mesh else ():
            at = p["attributes"]
            yield (self.g["materials"][p["material"]]["name"] if "material" in p else None, self.read(at["POSITION"]), self.read(at["NORMAL"]),
                   self.read(at["TEXCOORD_0"]) if "TEXCOORD_0" in at else None, self.read(p["indices"]).reshape(-1, 3).astype(np.int64))


class Atlas:
    """The baked maps of one atlas, shrunk (to about 3 cm a pixel) so a vertex reads the colour round it."""

    def __init__(self, folder, name, size=1024):
        def load(kind):
            path = os.path.join(folder, "tex", f"{name}_{kind}.jpg")
            return np.asarray(Image.open(path).convert("RGB").resize((size, size), Image.BOX), np.float32) / 255 if os.path.exists(path) else None

        self.colour, self.orm, self.height, self.size = linear(load("albedo")), load("orm"), load("height"), size

    def at(self, image, uv):
        x = np.floor((uv % 1.0) * self.size).astype(np.int64) % self.size
        return image[x[..., 1], x[..., 0]]


def pieces(points, triangles):
    """The number of the separate piece each triangle belongs to (corners at one place are joined)."""
    _, weld = np.unique(np.round(points * 1e4).astype(np.int64), axis=0, return_inverse=True)
    corners = weld.ravel()[triangles]
    label = np.arange(corners.max() + 1)
    while True:
        low, new = label[corners].min(1), label.copy()
        for k in range(3):
            np.minimum.at(new, corners[:, k], low)
        new = new[new]
        if np.array_equal(new, label):
            return np.unique(label[corners[:, 0]], return_inverse=True)[1].ravel()
        label = new


class Soup:
    """Triangles with their own corners: position, normal and atlas UV, an array each of (n, 3, k)."""

    def __init__(self, p, n, uv):
        self.p, self.n, self.uv = p, n, uv
        cross = np.cross(p[:, 1] - p[:, 0], p[:, 2] - p[:, 0])
        self.area = np.linalg.norm(cross, axis=1) / 2
        self.facing = cross / np.maximum(self.area[:, None] * 2, 1e-12)

    def __getitem__(self, which):
        return Soup(self.p[which], self.n[which], self.uv[which])

    def mean(self, values):
        return (values * self.area[:, None]).sum(0) / max(self.area.sum(), 1e-12)

    def cut(self, field):
        """Split along where ``field`` (one value a corner) is 0. Returns the triangles below it and above it."""
        above = field > 0
        count = above.sum(1)
        low, high = [self[count == 0]], [self[count == 3]]
        for lone, own, rest in ((1, high, low), (2, low, high)):
            rows = np.nonzero(count == lone)[0]
            if not len(rows):
                continue
            first = (above[rows] if lone == 1 else ~above[rows]).argmax(1)     # the corner alone on its side
            a, b, c = ((first + k) % 3 for k in range(3))
            t = [field[rows, a] / (field[rows, a] - field[rows, o]) for o in (b, c)]
            arrays = []
            for v in (self.p, self.n, self.uv):
                va, vb, vc = v[rows, a], v[rows, b], v[rows, c]
                ab, ac = va + (vb - va) * t[0][:, None], va + (vc - va) * t[1][:, None]
                arrays.append((np.stack([va, ab, ac], 1), np.concatenate([np.stack([ab, vb, vc], 1), np.stack([ab, vc, ac], 1)])))
            own.append(Soup(*(x[0] for x in arrays)))
            rest.append(Soup(*(x[1] for x in arrays)))
        return joined(low), joined(high)


    def refined(self, painted, smallest, largest=0.35, rounds=7):
        """Split edges until the corners can hold what ``painted`` (atlas UVs -> values) does between them. An edge's fate
        is its own, so two triangles that share it stay joined. smallest, largest: edge lengths (m) never and always split."""
        done, s = [], self
        steps = np.linspace(0, 1, 9)[1:-1]
        for _ in range(rounds):
            to = [1, 2, 0]
            length = np.linalg.norm(s.p - s.p[:, to], axis=2)
            ends = [painted(s.uv), painted(s.uv[:, to])]
            off = np.max([np.abs(painted(s.uv * (1 - t) + s.uv[:, to] * t) - ends[0] * (1 - t) - ends[1] * t) for t in steps], axis=0)
            split = (length > smallest) & ((off > 0.3) | (length > largest))
            count = split.sum(1)
            done.append(s[count == 0])
            if not count.any():
                break
            made = []
            for n in (1, 2, 3):
                rows = np.nonzero(count == n)[0]
                first = split[rows].argmax(1) if n == 1 else (split[rows].argmin(1) + 1) % 3 if n == 2 else np.zeros(len(rows), int)
                a, b, c = ((first + k) % 3 for k in range(3))       # the edge a-b is split; with two, b-c as well
                arrays = []
                for v in (s.p, s.n, s.uv):
                    va, vb, vc = v[rows, a], v[rows, b], v[rows, c]
                    ab, bc, ca = (va + vb) / 2, (vb + vc) / 2, (vc + va) / 2
                    arrays.append(np.concatenate([np.stack(t, 1) for t in {
                        1: ((va, ab, vc), (ab, vb, vc)), 2: ((ab, vb, bc), (va, ab, bc), (va, bc, vc)),
                        3: ((va, ab, ca), (ab, vb, bc), (ca, bc, vc), (ab, bc, ca))}[n]]))
                made.append(Soup(*arrays))
            s = joined(made)
        else:
            done.append(s)
        return joined(done)


def joined(soups):
    return Soup(*(np.concatenate([getattr(s, k) for s in soups]) for k in ("p", "n", "uv")))


def chance(point, salt=0):
    """A number in 0..1 for a piece, the same for it at every level of detail."""
    x, y, z = np.round(np.asarray(point) * 5)
    return float(np.modf(abs(np.sin(x * 12.9898 + y * 78.233 + z * 37.719 + salt * 4.1)) * 43758.5453)[0])


def axes(s):
    """A piece's own directions: along it, then the way its largest side faces, then across."""
    p, w = s.p.reshape(-1, 3), np.repeat(s.area, 3)
    centre = (p * w[:, None]).sum(0) / max(w.sum(), 1e-12)
    along = np.linalg.eigh((p - centre).T @ ((p - centre) * w[:, None]))[1][:, 2]
    along = along * np.sign(along[np.abs(along).argmax()])
    flat = s.facing - np.outer(s.facing @ along, along)
    size = np.linalg.norm(flat, axis=1)
    sides = flat[size > 0.8] / size[size > 0.8, None]
    if not len(sides):
        sides = np.array([np.cross(along, (0.0, 1.0, 0.0) if abs(along[1]) < 0.9 else (1.0, 0.0, 0.0))])
        sides /= np.linalg.norm(sides)
        face = sides[0]
    else:
        area = s.area[size > 0.8]
        score = [(area * (np.abs(sides @ d) > 0.97)).sum() for d in sides[:: max(1, len(sides) // 60)]]
        face = sides[:: max(1, len(sides) // 60)][int(np.argmax(score))]
    face = face * np.sign(face[np.abs(face).argmax()])
    return centre, along, face, np.cross(along, face)


def trimmed(s, band):
    """Texture coordinates on a band of the trim sheet, the grain along the piece."""
    centre, along, face, across = axes(s)
    top = 0.0
    for name, spec in TRIM.items():
        if name == band:
            break
        top += spec[0]
    room = TRIM[band][0] - 2 * TRIM_EDGE_M
    toward = np.abs(np.stack([s.facing @ face, s.facing @ across, s.facing @ along], 1)).argmax(1)
    uv = np.empty(s.p.shape[:2] + (2,))
    for side, (u, v) in enumerate(((along, across), (along, face), (face, across))):
        rows = toward == side
        if not rows.any():
            continue
        a, b = s.p[rows] @ u, (s.p[rows] - centre) @ v
        low, span = b.min(), np.ptp(b)
        start = chance(centre, side) * max(0.0, room - span)
        uv[rows, :, 0] = (a + 7 * chance(centre, 3)) / TRIM_M
        uv[rows, :, 1] = (top + TRIM_EDGE_M + start + (b - low) * min(1.0, room / max(span, 1e-6))) / TRIM_M
    return uv


def walled(s):
    """Texture coordinates in metres, level on a wall: along it and down."""
    side = np.abs(s.facing).argmax(1)
    p = s.p
    uv = np.where((side == 0)[:, None, None], np.stack([p[..., 2], -p[..., 1]], 2), np.stack([p[..., 0], -p[..., 1]], 2))
    return np.where((side == 1)[:, None, None], np.stack([p[..., 0], p[..., 2]], 2), uv)


def sheeted(s):
    """Texture coordinates in metres over a sheet of iron, each sheet from another place on the texture."""
    centre, along, face, across = axes(s)
    return np.stack([(s.p - centre) @ along + 5 * chance(centre, 1), (s.p - centre) @ across + 5 * chance(centre, 2)], 2)


def ground_dust(p):
    return 0.45 * smooth(0.75 - p[..., 1], 0, 0.75)


def paint(s, atlas, dirt=0.0, wear=0.0):
    """The vertex paint: dirt, wear, no water, and the occlusion the atlas had."""
    shade = atlas.at(atlas.orm, s.uv)[..., 0]
    grime = 0.3 * (1 - shade) ** 1.5
    return np.stack([np.clip(dirt + grime, 0, 1) * np.ones(shade.shape), wear * np.ones(shade.shape), np.zeros(shade.shape), np.clip(shade, 0.12, 1)], 2)


class Model:
    """Collects painted triangles by level and material, and writes them as glTF."""

    def __init__(self):
        self.levels, self.colliders, self.kept, self.origin = {}, [], {}, {}

    def add(self, level, material, s, uv, colours):
        self.levels.setdefault(level, {}).setdefault(material, []).append((s.p, s.n, uv, colours))

    def write(self, path, name, materials):
        blob, views, accessors, meshes, nodes, used = bytearray(), [], [], [], [], []

        def store(a, kind, target, **more):
            blob.extend(b"\0" * (-len(blob) % 4))
            views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": a.nbytes, "target": target})
            blob.extend(a.tobytes())
            component = {"f": 5126, "I": 5125, "H": 5123}[a.dtype.char if a.dtype.char != "L" else "I"]
            accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": a.shape[0], "type": kind, **more})
            return len(accessors) - 1

        def primitive(material, p, n, uv=None, colours=None, triangles=None):
            if triangles is None:       # one vertex for every corner that is the same in all it holds
                flat = [np.asarray(x, np.float32).reshape(-1, x.shape[-1]) for x in (p, n, uv)]
                c = np.round(colours.reshape(-1, 4) * 65535).astype(np.uint16)
                key = np.concatenate([np.round(flat[0] * 2e4), np.round(flat[1] * 200), np.round(flat[2] * 2e4), c // 256], 1).astype(np.int64)
                _, first, index = np.unique(key, axis=0, return_index=True, return_inverse=True)
                p, n, uv, colours = (x[first] for x in (*flat, c))
                triangles = index.reshape(-1, 3)
                triangles = triangles[(triangles[:, 0] != triangles[:, 1]) & (triangles[:, 1] != triangles[:, 2]) & (triangles[:, 0] != triangles[:, 2])]
            length = np.linalg.norm(n, axis=1, keepdims=True)
            at = {"POSITION": store(np.asarray(p, np.float32), "VEC3", 34962, min=p.min(0).tolist(), max=p.max(0).tolist()),
                  "NORMAL": store((n / np.maximum(length, 1e-9)).astype(np.float32), "VEC3", 34962)}
            if uv is not None:
                at["TEXCOORD_0"] = store(np.asarray(uv, np.float32), "VEC2", 34962)
            if colours is not None:
                at["COLOR_0"] = store(colours, "VEC4", 34962, normalized=True)
            out = {"attributes": at, "indices": store(triangles.astype(np.uint32).reshape(-1, 1), "SCALAR", 34963)}
            if material:
                if material not in used:
                    used.append(material)
                out["material"] = used.index(material)
            return out

        def node(suffix, primitives, **more):
            meshes.append({"name": name + suffix, "primitives": primitives})
            nodes.append({"mesh": len(meshes) - 1, "name": name + suffix, **more})

        if self.colliders:
            node("_COL", [primitive(None, p, n, triangles=t) for p, n, t in self.colliders])
        report = []
        for level in sorted(self.levels):
            made = [primitive(m, *(np.concatenate([part[k] for part in parts]) for k in range(4))) for m, parts in sorted(self.levels[level].items())]
            made += [primitive(m, p, n, uv, None, t) for m, p, n, uv, t in self.kept.get(level, ())]
            node(f"_LOD{level}", made, extras={"lodScreenSize": HAND_OVER[self.origin[level]]})
            report.append(tuple(sum(accessors[i]["count"] for i in ids) // k for ids, k in
                                (([x["indices"] for x in made], 3), ([x["attributes"]["POSITION"] for x in made], 1))))
        g = {"asset": {"version": "2.0", "generator": "tools/blender/village/homestead.py"}, "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}],
             "nodes": nodes, "meshes": meshes, "accessors": accessors, "bufferViews": views,
             "materials": [{"name": m, "doubleSided": True, "extras": {"material": materials(m)}} for m in used],
             "buffers": [{"uri": os.path.basename(path) + ".bin", "byteLength": len(blob)}]}
        with open(path + ".bin", "wb") as f:
            f.write(blob)
        with open(path + ".gltf", "w") as f:
            json.dump(g, f, separators=(",", ":"))
            f.write("\n")
        print(f"{name}: " + ", ".join(f"{t} triangles {v} vertices" for t, v in report) + f", {len(used)} materials, {len(blob) / 1e6:.1f} MB")


def soup_of(p, n, uv, t):
    return Soup(p[t].astype(np.float64), n[t].astype(np.float64), uv[t].astype(np.float64))


def band_means(assets):
    a = linear(np.asarray(Image.open(os.path.join(assets, "textures", "village", "trim_albedo.jpg")).convert("RGB"), np.float32) / 255)
    top, out = 0.0, {}
    for name, spec in TRIM.items():
        out[name] = a[int(top / TRIM_M * len(a)) + 8:int((top + spec[0]) / TRIM_M * len(a)) - 8].mean((0, 1))
        top += spec[0]
    return out


class House:
    def __init__(self, assets):
        self.folder, self.means, self.atlases = os.path.join(assets, "models", "homestead"), band_means(assets), {}

    def atlas(self, name):
        if name not in self.atlases:
            self.atlases[name] = Atlas(self.folder, name)
        return self.atlases[name]

    def tint(self, colour, band):
        """The trim material whose tone on that band is nearest to a colour."""
        want = np.log(np.maximum(colour, 0.01))
        return min(TINTS, key=lambda m: ((np.log(self.means[band] * TINTS[m]) - want) ** 2).sum())

    def wood(self, model, level, s, atlas):
        """A plank, post or beam: grey ones off the sheet's planks, the rest off its beams, painted ones off its painted planks."""
        colours = atlas.at(atlas.colour, s.uv.mean(1))
        colour = s.mean(colours)
        teal = float((s.area * (colours[:, 1] > colours[:, 0] * 1.02)).sum() / max(s.area.sum(), 1e-12))
        if teal > 0.12:
            bare = smooth(atlas.at(atlas.colour, s.uv) @ np.array([1.0, -1.0, 0.0]), -0.02, 0.04)
            model.add(level, "village_trim", s, trimmed(s, "painted"), paint(s, atlas, 0.3 + 0.4 * bare))
            return
        band = "planks" if colour[2] > 0.5 * colour[0] else "beam"
        model.add(level, self.tint(colour, band), s, trimmed(s, band), paint(s, atlas, 0.06 + ground_dust(s.p)))

    def wall_piece(self, model, level, s, atlas, fine):
        size = np.ptp(s.p.reshape(-1, 3), axis=0)
        low = s.p[..., 1].min()
        if s.area.sum() > 40 and size[1] < 1.3:             # the footing the whole house stands on: brick, bare
            model.add(level, "village_wall_earth", s, walled(s), paint(s, atlas, 0.15 + ground_dust(s.p), 1.0))
        elif size[1] > 0.25 and s.area.sum() > 1.5:        # a wall's coat of plaster, or the gable's
            bricked_up = size[0] < 0.3 and s.p[..., 0].mean() > 0        # the wall with the bricked-up window

            def bare(uv):       # down to the brick: hollow in the height map, or that window's clay
                c = np.maximum(atlas.at(atlas.colour, uv), 1e-4)
                clay = smooth(c[..., 2] / c[..., 0], 0.13, 0.165) * (1 - smooth(c[..., 1] / c[..., 0], 0.47, 0.51))
                return np.maximum(1 - smooth(atlas.at(atlas.height, uv)[..., 0], 0.5, 0.75), clay * bricked_up)

            def flaked(uv):     # down to the undercoat, greyer than the ochre
                c = np.maximum(atlas.at(atlas.colour, uv), 1e-4)
                return smooth(c[..., 1] / c[..., 0], 0.48, 0.56) * (1 - bare(uv))

            if fine:
                s = s.refined(lambda uv: np.maximum(bare(uv), flaked(uv) * 0.9), fine)
            off = bare(s.uv)
            model.add(level, "village_wall_marigold", s, walled(s), paint(s, atlas, 0.95 * flaked(s.uv) + 0.5 * ground_dust(s.p - [0, FLOOR_Y, 0]), off))
        elif low > 2.5:                                     # a lintel
            self.wood(model, level, s, atlas)
        elif (colour := s.mean(atlas.at(atlas.colour, s.uv.mean(1))))[2] < 0.42 * colour[0]:     # a clay brick of the plinth
            moved = walled(s) + 2 * np.array([chance(s.p.mean((0, 1)), 1), chance(s.p.mean((0, 1)), 2)])
            model.add(level, "village_wall_earth", s, moved, paint(s, atlas, 0.1))
        else:                                               # a stone of it
            model.add(level, self.tint(s.mean(atlas.at(atlas.colour, s.uv.mean(1))), "concrete"), s, trimmed(s, "concrete"),
                      paint(s, atlas, 0.25 + ground_dust(s.p)))

    def room_piece(self, model, level, s, atlas):
        if np.ptp(s.p[..., 1]) < 0.2:                       # the floor
            model.add(level, "village_wall_earth", s, walled(s), paint(s, atlas, 0.15))
            return
        along = s.p[..., 0] + s.p[..., 2]
        line = DADO_Y + 0.004 * np.sin(along * 9.1) + 0.003 * np.sin(along * 23.7 + 1.0)
        for colour, part in zip(("village_wall_sage", "village_wall_sand"), s.cut(s.p[..., 1] - line)):
            if not len(part.p):
                continue
            # Flaked paint shows the clay under it: dust on the wall does the same.
            c = atlas.at(atlas.colour, part.uv)
            flaked = smooth(c[..., 0] - c[..., 1], 0.0, 0.08) if colour.endswith("sage") else 0.0
            model.add(level, colour, part, walled(part), paint(part, atlas, 0.8 * flaked * (np.abs(part.p[..., 1] - DADO_Y) > 0.03)))

    def iron(self, model, level, s, atlas):
        c = atlas.at(atlas.colour, s.uv)
        rust = smooth((c.max(-1) - c.min(-1)) / np.maximum(c.max(-1), 1e-4), 0.25, 0.65)
        model.add(level, "village_iron", s, sheeted(s), paint(s, atlas, 0.0, rust))

    def part(self, name, out):
        """One of the house's models (walls, timber, roof, openings) from shared textures."""
        source, model = Source(self.folder, name), Model()
        model.colliders = [(p, n, t) for _, p, n, _, t in source.node(name + "_COL")]
        for level, taken in enumerate(LEVELS.get(name, (0, 1, 2))):
            model.origin[level] = taken
            for at in sorted({taken, max(taken, STONES_FROM)} if name == "walls" else {taken}):
                for material, p, n, uv, t in source.node(f"{name}_LOD{at}"):
                    atlas_name = material.replace("homestead_", "")
                    if "alpha" in atlas_name:
                        if name == "openings":              # curtains and glass
                            model.kept.setdefault(level, []).append((material, p, n, uv, t))
                        continue
                    atlas, s = self.atlas(atlas_name), soup_of(p, n, uv, t)
                    owner = pieces(p, t)
                    order = np.argsort(owner, kind="stable")
                    for rows in np.split(order, np.nonzero(np.diff(owner[order]))[0] + 1):
                        piece = s[rows]
                        small = name == "walls" and atlas_name == "walls_ext" and np.ptp(piece.p.reshape(-1, 3), axis=0).max() < 0.7
                        if name == "walls" and at != (max(taken, STONES_FROM) if small else taken):
                            continue
                        if name == "roof" and "roof" in atlas_name:
                            fixing = np.ptp(piece.p.reshape(-1, 3), axis=0).max() < 0.08
                            if fixing and taken > 0:
                                continue
                            self.iron(model, level, piece, atlas)
                        elif atlas_name == "walls_ext":
                            self.wall_piece(model, level, piece, atlas, (0.05, 0.14, 0)[taken])
                        elif atlas_name == "walls_int":
                            self.room_piece(model, level, piece, atlas)
                        else:
                            self.wood(model, level, piece, atlas)
        folder = {True: "materials/village/", False: "materials/homestead/"}
        model.write(os.path.join(out, "homestead_" + name), "homestead_" + name, lambda m: folder[m.startswith("village")] + m + ".material")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=ASSETS, help="the game's assets folder, with models/homestead and textures/village")
    ap.add_argument("--part", choices=("walls", "timber", "roof", "openings"), help="only this one")
    args = ap.parse_args(argv)
    out = os.path.join(args.assets, "models", "village")
    os.makedirs(out, exist_ok=True)
    house = House(args.assets)
    for name in [args.part] if args.part else ("walls", "timber", "roof", "openings"):
        house.part(name, out)


if __name__ == "__main__":
    main()
