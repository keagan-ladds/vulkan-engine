"""Close the foot of the backdrop hills: ``python3 hills_skirt.py [hills.gltf]`` (numpy, no Blender).

The hill sheet starts ``NEAR_M`` from the house. Where the hills are already high there, its cut edge hangs over the
plain and the sky shows below it. This drops a skirt from that edge to under the terrain, in place, in the exported
``hills.gltf`` / ``hills.bin``. The skirt takes the edge's normals and the texture mirrored about the edge, so it
reads as the slope going on. ``game_export.py --part hills`` runs it; a file that has its skirt is left alone.
"""
import json
import os
import sys

import numpy as np

NEAR_M = 450.0      # HILLS_NEAR_M of game_export.py
EDGE_M = 20.0       # the cut edge's vertices lie within this of it (thinning moves them)
FOOT_Y = -8.0       # the skirt's lower edge, against the yard's level: under the terrain
MIN_DROP_M = 0.5    # an edge this close to the foot needs none
TYPES = {5126: "<f4", 5125: "<u4", 5123: "<u2"}
WIDTH = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}


def add_skirt(path):
    """Add the skirt to the exported hills at `path`. Returns the triangles added (0 = it had one)."""
    with open(path) as f:
        g = json.load(f)
    mesh = g["meshes"][0]
    if mesh.get("extras", {}).get("skirt"):
        return 0
    bin_path = os.path.join(os.path.dirname(path), g["buffers"][0]["uri"])
    with open(bin_path, "rb") as f:
        raw = f.read()

    def read(i):
        a, v = g["accessors"][i], g["bufferViews"][g["accessors"][i]["bufferView"]]
        assert "byteStride" not in v, "expected tightly packed attributes"
        n = WIDTH[a["type"]]
        return np.frombuffer(raw, TYPES[a["componentType"]], a["count"] * n, v.get("byteOffset", 0)).reshape(-1, n)

    prim = mesh["primitives"][0]
    names = list(prim["attributes"])
    data = {k: read(prim["attributes"][k]).copy() for k in names}
    tri = read(prim["indices"]).reshape(-1, 3).astype(np.int64)
    pos, uv = data["POSITION"], data["TEXCOORD_0"]
    r = np.hypot(pos[:, 0], pos[:, 2])

    # the cut edge: edges of one triangle only (vertices split by the exporter count as one), near NEAR_M
    weld = np.unique(np.round(pos, 3), axis=0, return_inverse=True)[1].reshape(-1)
    edges = np.concatenate([tri[:, [0, 1]], tri[:, [1, 2]], tri[:, [2, 0]]])
    key = np.sort(weld[edges], axis=1)
    _, first, count = np.unique(key, axis=0, return_index=True, return_counts=True)
    edges = edges[first[count == 1]]
    edges = edges[(r[edges] < NEAR_M + EDGE_M).all(1) & (pos[edges, 1] > FOOT_Y + MIN_DROP_M).all(1)]

    top = np.unique(edges)
    lower = {k: data[k][top].copy() for k in names}
    lower["POSITION"][:, 1] = FOOT_Y
    per_metre = np.polyfit(r, uv[:, 1], 1)[0]                     # the texture's step along a metre into the hills
    lower["TEXCOORD_0"][:, 1] += (pos[top, 1] - FOOT_Y) * per_metre
    below = np.full(len(pos), -1)
    below[top] = len(pos) + np.arange(len(top))
    a, b = edges.T
    # (an edge of the sheet runs a -> b; the skirt below it runs b -> a, so both face the same way)
    tri = np.concatenate([tri, np.stack([b, a, below[a]], 1), np.stack([b, below[a], below[b]], 1)])
    data = {k: np.concatenate([data[k], lower[k]]) for k in names}

    blob = b""
    big = len(data["POSITION"]) > 65535
    for i, array in [(prim["attributes"][k], data[k].astype("<f4")) for k in names] + \
                    [(prim["indices"], tri.astype("<u4" if big else "<u2").reshape(-1, 1))]:
        accessor = g["accessors"][i]
        view = g["bufferViews"][accessor["bufferView"]]
        view["byteOffset"], view["byteLength"] = len(blob), array.nbytes
        accessor["count"] = len(array)
        blob += array.tobytes() + b"\0" * (-array.nbytes % 4)
    g["accessors"][prim["indices"]]["componentType"] = 5125 if big else 5123
    box = g["accessors"][prim["attributes"]["POSITION"]]
    box["min"], box["max"] = data["POSITION"].min(0).tolist(), data["POSITION"].max(0).tolist()
    g["buffers"][0]["byteLength"] = len(blob)
    mesh.setdefault("extras", {})["skirt"] = True
    with open(bin_path, "wb") as f:
        f.write(blob)
    with open(path, "w") as f:
        json.dump(g, f, indent="\t")
        f.write("\n")
    return 2 * len(edges)


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    target = sys.argv[1] if len(sys.argv) > 1 else os.path.join(here, "../../../sandbox/assets/models/homestead/hills.gltf")
    print("%d triangles added" % add_skirt(target))
