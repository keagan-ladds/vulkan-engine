"""Savanna grass out of real blades: no pictures, every blade a folded, tapering, bent strip coloured at its corners.

For grass seen close and against a low sun: a blade then shines on one side and glows on the other (GrassLayer's
bladeLight), which a picture of a tuft on a card can't. In the manner of models/savannah_grass.glb, with thinner blades.

    python3 tools/blender/savanna/blades.py [out dir]      # models/savanna/blades_*.gltf; needs numpy only

Each file is a chain of four levels (<Name>_LOD0..3) for a GrassLayer: root at the origin, 1 high, so all lengths below
are shares of the tuft's height. Further levels keep fewer blades and make them wider by as much.
"""
import json
import math
import os
import sys

import numpy as np

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "sandbox", "assets", "models", "savanna")

# Linear colours.
PALE, GOLD, RUST, OLIVE, EARTH = (np.array(c) for c in ((0.62, 0.47, 0.22), (0.56, 0.36, 0.12), (0.36, 0.17, 0.07), (0.15, 0.17, 0.045), (0.16, 0.10, 0.05)))

# blades, their width, length range, how far they start from the middle, lean at the root and droop along the blade (radians),
# share of green ones; stalks (with a seed head) and the head's length.
KINDS = {
    "red_oat": dict(seed=11, blades=120, width=0.0105, length=(0.35, 0.78), base=0.13, lean=(0.05, 0.62), droop=(0.2, 1.5), green=0.22, stalks=15, head=0.17, head_colour=RUST),
    "thatch": dict(seed=12, blades=130, width=0.0085, length=(0.45, 0.92), base=0.11, lean=(0.03, 0.42), droop=(0.1, 1.0), green=0.10, stalks=20, head=0.24, head_colour=PALE),
    "tussock": dict(seed=13, blades=140, width=0.017, length=(0.55, 1.05), base=0.20, lean=(0.10, 0.95), droop=(0.3, 1.6), green=0.32, stalks=0, head=0.0, head_colour=GOLD),
}
# Per level: every how manieth blade and stalk, times wider, pieces along a blade, folded, spikelets a head.
LEVELS = ((1, 1, 1.0, 5, True, 16), (2, 2, 1.7, 3, False, 7), (6, 3, 4.2, 2, False, 1), (15, 8, 9.0, 1, False, 1))


class Mesh:
    def __init__(self):
        self.p, self.n, self.uv, self.c, self.i = [], [], [], [], []
        self.count = 0

    def add(self, points, normals, uvs, colours, triangles):
        self.p += list(points)
        self.n += list(normals)
        self.uv += list(uvs)
        self.c += list(colours)
        self.i += [[self.count + k for k in t] for t in triangles]
        self.count += len(points)


def unit(v):
    return v / max(np.linalg.norm(v), 1e-9)


def path(root, heading, lean, droop, length, pieces, kink=None):
    """The blade's middle line: starts `lean` off the vertical towards `heading` and bends over by `droop` more on its way."""
    out, at, fine = [root], root.copy(), 12
    side = np.array([math.cos(heading), 0.0, math.sin(heading)])
    for k in range(fine):
        t = (k + 0.5) / fine
        a = lean + droop * t ** 1.6 + (kink[1] if kink and t > kink[0] else 0.0)
        at = at + (side * math.sin(a) + np.array([0.0, math.cos(a), 0.0])) * (length / fine)
        out.append(at.copy())
    out = np.array(out)
    s = np.linspace(0, fine, pieces + 1)
    return np.array([[np.interp(x, range(fine + 1), out[:, j]) for j in range(3)] for x in s])


def ribbon(mesh, line, width, facing, twist, folded, colours, taper=1.7):
    """A strip along `line`: folded along its midrib or flat, ending in a point."""
    n, points, normals, uvs, cols, tris = len(line), [], [], [], [], []
    row = 3 if folded else 2
    for k in range(n):
        t = k / (n - 1)
        along = unit(line[min(k + 1, n - 1)] - line[max(k - 1, 0)])
        a = facing + twist * t
        across = np.array([math.cos(a), 0.0, math.sin(a)])
        across = unit(across - along * across.dot(along))
        normal = unit(np.cross(across, along))
        c = np.append(colours(t), 1.0)
        if k == n - 1:
            points.append(line[k]); normals.append(normal); uvs.append((0.5, t)); cols.append(c)
            break
        half = 0.5 * width * (0.65 + 0.35 * min(t * 4.0, 1.0)) * (1.0 - t ** taper)
        for j in range(row):
            u = j / (row - 1) * 2.0 - 1.0
            points.append(line[k] + across * (u * half) - normal * (0.35 * half if folded and j == 1 else 0.0))
            normals.append(unit(normal + across * (0.35 * u if folded else 0.0)))
            uvs.append((0.5 + 0.5 * u, t))
            cols.append(c * (np.array([0.86, 0.86, 0.86, 1.0]) if folded and j == 1 else 1.0))
        if k < n - 2:
            for j in range(row - 1):
                b = k * row + j
                tris += [(b, b + 1, b + row), (b + 1, b + row + 1, b + row)]
        else:
            tris += [(k * row + j, k * row + j + 1, (k + 1) * row) for j in range(row - 1)]
    mesh.add(points, normals, uvs, cols, tris)


def tuft(kind, level):
    rng = np.random.default_rng(kind["seed"])
    blade_step, stalk_step, wider, pieces, folded, spikelets = LEVELS[level]
    mesh = Mesh()
    for b in range(kind["blades"]):
        r = rng.random(16)                                          # (always as many: every level has the same blades)
        if b % blade_step:
            continue
        around = r[0] * math.tau
        out = math.sqrt(r[1])
        root = np.array([math.cos(around), 0.0, math.sin(around)]) * (out * kind["base"])
        heading = around + (r[2] - 0.5) * 1.8
        lean = kind["lean"][0] + (kind["lean"][1] - kind["lean"][0]) * (0.25 * r[3] + 0.75 * out * r[4] ** 0.7)
        droop = kind["droop"][0] + (kind["droop"][1] - kind["droop"][0]) * r[5] ** 2
        length = kind["length"][0] + (kind["length"][1] - kind["length"][0]) * r[6]
        kink = (0.35 + 0.4 * r[7], 0.7 + 0.9 * r[8]) if r[9] < 0.12 else None     # (a few are broken over)
        own = GOLD * (1 - r[10]) + PALE * r[10]
        if r[11] < 0.12:
            own = RUST * 1.15
        own = own * (0.8 + 0.4 * r[12])
        green = 0.55 + 0.45 * r[13] if r[14] < kind["green"] else 0.12 * r[13]

        def colours(t, own=own, green=green):
            c = own * (1 - green * (1 - 0.75 * t)) + OLIVE * green * (1 - 0.75 * t)
            foot = max(0.0, 1.0 - t / 0.18)
            return c * (1 - 0.7 * foot) + EARTH * 0.7 * foot

        ribbon(mesh, path(root, heading, lean, droop, length, pieces, kink), kind["width"] * (0.7 + 0.6 * r[15]) * wider, heading + math.pi / 2 + (r[2] - 0.5) * 2.0, (r[8] - 0.5) * 2.4,
               folded, colours)
    for s in range(kind["stalks"]):
        r = rng.random(10)
        head = rng.random((16, 4))
        if s % stalk_step:
            continue
        around = r[0] * math.tau
        root = np.array([math.cos(around), 0.0, math.sin(around)]) * (math.sqrt(r[1]) * kind["base"] * 0.6)
        heading = around + (r[2] - 0.5) * 1.2
        length = 0.86 + 0.24 * r[3]
        line = path(root, heading, 0.03 + 0.24 * r[4], 0.1 + 0.55 * r[5] ** 2, length, max(pieces, 2))
        stem = PALE * (0.75 + 0.3 * r[6])
        ribbon(mesh, line, kind["width"] * 0.42 * wider, r[7] * 6.28, 0.6, False, lambda t, stem=stem: stem * (0.55 + 0.45 * min(t * 3, 1.0)), taper=6.0)
        fine = path(root, heading, 0.03 + 0.24 * r[4], 0.1 + 0.55 * r[5] ** 2, length, 12)
        for k in range(spikelets):
            h = head[k]
            t = 1.0 - kind["head"] * (k + 0.3 * h[0]) / spikelets if spikelets > 1 else 1.0 - kind["head"]
            at = np.array([np.interp(t * 12, range(13), fine[:, j]) for j in range(3)])
            turn = k * 2.4 + h[1] * 1.2
            size = (0.045 + 0.03 * h[2]) if spikelets > 1 else kind["head"]
            if spikelets == 7:
                size *= 1.35
            off = 0.35 + 0.5 * h[3] if spikelets > 1 else 0.05
            c = kind["head_colour"] * (0.8 + 0.5 * h[0])
            ribbon(mesh, path(at, turn, off, 0.5, size, 2), size * (0.2 if spikelets > 1 else 0.13), turn + 1.57, 0.4, False, lambda t, c=c: c * (1 - 0.35 * t) + PALE * 0.35 * t, taper=2.2)
    p = np.array(mesh.p, "f4")
    return p, np.array(mesh.n, "f4"), np.array(mesh.uv, "f4"), np.clip(np.array(mesh.c, "f4"), 0, 1), np.array(mesh.i, "u4")


def write(name, kind, folder):
    title = "".join(w.capitalize() for w in name.split("_")) + "Blades"
    levels = [tuft(kind, level) for level in range(len(LEVELS))]
    high = levels[0][0][:, 1].max()
    blob, views, accessors, meshes, nodes = b"", [], [], [], []

    def store(a, kind_, target, component=5126):
        nonlocal blob
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": a.nbytes, "target": target})
        accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": len(a.reshape(-1) if kind_ == "SCALAR" else a), "type": kind_})
        blob += a.tobytes()
        return len(accessors) - 1

    for level, (p, n, uv, c, i) in enumerate(levels):
        p = p / high
        at = {"POSITION": store(p, "VEC3", 34962), "NORMAL": store(n, "VEC3", 34962), "TEXCOORD_0": store(uv, "VEC2", 34962), "COLOR_0": store(c, "VEC4", 34962)}
        accessors[at["POSITION"]].update(min=p.min(0).tolist(), max=p.max(0).tolist())
        meshes.append({"name": f"{title}_LOD{level}", "primitives": [{"attributes": at, "indices": store(i.reshape(-1), "SCALAR", 34963, 5125), "material": 0}]})
        nodes.append({"name": f"{title}_LOD{level}", "mesh": level})
        print(f"{title}_LOD{level}: {len(i)} triangles, {np.abs(p[:, [0, 2]]).max():.2f} wide to a side")
    gltf = {"asset": {"version": "2.0", "generator": "tools/blender/savanna/blades.py"}, "scene": 0, "scenes": [{"nodes": list(range(len(nodes)))}], "nodes": nodes, "meshes": meshes,
            "materials": [{"name": "savanna_blades", "doubleSided": True, "pbrMetallicRoughness": {"metallicFactor": 0.0, "roughnessFactor": 0.85}}],
            "buffers": [{"uri": f"blades_{name}.bin", "byteLength": len(blob)}], "bufferViews": views, "accessors": accessors}
    with open(os.path.join(folder, f"blades_{name}.bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(folder, f"blades_{name}.gltf"), "w") as f:
        json.dump(gltf, f, indent=1)
        f.write("\n")


if __name__ == "__main__":
    folder = sys.argv[1] if len(sys.argv) > 1 else OUT
    os.makedirs(folder, exist_ok=True)
    for name, kind in KINDS.items():
        write(name, kind, folder)
