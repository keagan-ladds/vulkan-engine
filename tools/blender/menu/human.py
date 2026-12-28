"""A human body to dress: MakeHuman's base mesh, morphed, fitted with its clothes' cuts and posed (CC0; see fetch()).

Points are metres in Blender's axes: Z up, the person looks along +Y, so their right hand is at +X.
"""
import gzip
import io
import json
import math
import os
import struct
import tarfile
import urllib.request

import numpy as np

PACKAGE = "https://registry.npmjs.org/ara3d-data/-/ara3d-data-1.4.0.tgz"     # MakeHuman's core assets, packed; CC0 1.0
CACHE = os.environ.get("MENU_CACHE", os.path.join(os.path.dirname(os.path.abspath(__file__)), "cache"))
FOLDER = os.path.join(CACHE, "human")


def fetch():
    """Download the package once and unpack the few files used, by name, into the cache."""
    if os.path.exists(os.path.join(FOLDER, "base.pack")):
        return
    data = urllib.request.urlopen(urllib.request.Request(PACKAGE, headers={"User-Agent": "asset-fetcher/1.0"}), timeout=300).read()
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        for member in tar:
            head, _, name = member.name.partition("package/assets/")
            if not member.isfile() or head or ".." in name or not name.endswith((".pack", ".txt", ".jpg", ".png")):
                continue
            path = os.path.join(FOLDER, *name.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(tar.extractfile(member).read())


KINDS = {"Uint8Array": np.uint8, "Uint16Array": np.uint16, "Uint32Array": np.uint32, "Int16Array": np.int16, "Int32Array": np.int32, "Float32Array": np.float32}


def pack(name):
    with gzip.open(os.path.join(FOLDER, name + ".pack")) as f:
        data = f.read()
    assert data[:4] == b"MHP1"
    size = struct.unpack("<I", data[4:8])[0]
    head = json.loads(data[8:8 + size])
    return head["meta"], {a["name"]: np.frombuffer(data, KINDS[a["type"]], a["length"], 8 + size + a["offset"]) for a in head["arrays"]}


def to_blender(p):
    return np.stack([-p[:, 0], p[:, 2], p[:, 1]], 1) * 0.1


def rotation(axis, angle):
    x, y, z = np.asarray(axis, float) / np.linalg.norm(axis)
    c, s = math.cos(angle), math.sin(angle)
    k = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    return np.eye(3) + s * k + (1 - c) * k @ k


def arc(a, b):
    """The shortest turn from direction ``a`` to ``b``: (axis, angle)."""
    a, b = a / np.linalg.norm(a), np.asarray(b, float) / np.linalg.norm(b)
    axis = np.cross(a, b)
    n = np.linalg.norm(axis)
    return (axis / n if n > 1e-9 else np.array([1.0, 0, 0])), math.atan2(n, float(a @ b))


class Human:
    """The body with ``morphs`` ({target name: weight})."""

    def __init__(self, morphs):
        fetch()
        self.meta, a = pack("base")
        tmeta, t = pack("targets")
        self.base = a["positions"].reshape(-1, 3).astype(float).copy()
        index = t["idx"].astype(int)                 # (each number is the step from the one before)
        delta = np.stack([(t[k + "lo"].astype(np.uint16) | t[k + "hi"].astype(np.uint16) << 8).astype(np.int16) for k in "xyz"], 1).astype(float)
        quads = a["faceVerts"].reshape(-1, 4).astype(int)
        for name, weight in morphs.items():
            start, count, scale = tmeta["targets"][name]
            move = np.zeros_like(self.base)
            move[np.cumsum(index[start:start + count])] = delta[start:start + count] * scale * weight
            # (a few points at the fingers' and toes' ends have stray moves in the source: they go with their neighbours)
            total, shares = np.zeros_like(move), np.zeros(len(move))
            for i, j in ((0, 1), (1, 2), (2, 3), (3, 0)):
                for p, q in ((quads[:, i], quads[:, j]), (quads[:, j], quads[:, i])):
                    np.add.at(total, p, move[q])
                    np.add.at(shares, p, 1)
            mean = total / np.maximum(shares, 1)[:, None]
            stray = (np.linalg.norm(move - mean, axis=1) > 0.25) & (shares > 0)
            move[stray] = mean[stray]
            self.base += move
        self.points = to_blender(self.base)
        self.floor = self.points[a["faceVerts"].astype(int)][:, 2].min()
        self.faces, self.face_uvs, self.uvs = a["faceVerts"].reshape(-1, 4).astype(int), a["faceUVs"].reshape(-1, 4).astype(int), a["uvs"].reshape(-1, 2)
        self.points[:, 2] -= self.floor
        joints = {k: self.points[v].mean(0) for k, v in self.meta["joints"].items()}
        self.bones = {b["name"]: (b["parent"], joints[b["head"]], joints[b["tail"]]) for b in self.meta["bones"]}
        self.order = []
        while len(self.order) < len(self.bones):
            self.order += [n for n, b in self.bones.items() if n not in self.order and (b[0] in self.order or b[0] not in self.bones)]
        number = {b["name"]: i for i, b in enumerate(self.meta["bones"])}
        off, bone, val = a["wOff"].astype(int), a["wBone"].astype(int), a["wVal"].astype(float)
        if val.max() > 1.5:
            val = val / val.max()
        self.weights = np.zeros((len(self.points), len(number)))
        for v in range(len(self.points)):
            self.weights[v, bone[off[v]:off[v + 1]]] = val[off[v]:off[v + 1]]
        self.weights /= np.maximum(self.weights.sum(1, keepdims=True), 1e-9)
        self.number = number

    def proxy(self, name):
        """A piece made to fit the body: points, faces, their texture corners, the uvs, and its points' bone weights."""
        meta, a = pack("proxies/" + name)
        refs, w, off = a["refs"].reshape(-1, 3).astype(int), a["weights"].reshape(-1, 3).astype(float), a["offsets"].reshape(-1, 3).astype(float)
        scale = np.array([abs(self.base[p, k] - self.base[q, k]) / d for k, (p, q, d) in enumerate(meta["scale"])])
        points = to_blender((self.base[refs] * w[..., None]).sum(1) + off * scale)
        points[:, 2] -= self.floor
        weights = (self.weights[refs] * np.clip(w, 0, None)[..., None]).sum(1)
        weights /= np.maximum(weights.sum(1, keepdims=True), 1e-9)
        return points, a["faceVerts"].reshape(-1, 4).astype(int), a["faceUVs"].reshape(-1, 4).astype(int), a["uvs"].reshape(-1, 2), weights

    def solve(self, plan):
        """The turns of ``plan``: bone -> functions (frame of its parent 3x3, its head, its tail as they are) -> (axis, angle).
        A function's ``to`` names the bone whose head it takes for the tail (a limb is two bones long)."""
        turns, frames = {}, {}
        for n in self.order:
            parent, head, tail = self.bones[n]
            r, t = frames.get(parent, (np.eye(3), np.zeros(3)))
            for step in plan.get(n, []):
                end = self.bones[step.to][1] if getattr(step, "to", None) else tail
                axis, angle = step(r, r @ head + t, r @ end + t)
                turns.setdefault(n, []).append((r.T @ np.asarray(axis, float), angle))
                q = rotation(axis, angle)
                p = r @ head + t
                r, t = q @ r, q @ (t - p) + p
            frames[n] = (r, t)
        return turns

    def frames(self, turns, amount=1.0):
        """Every bone's (3x3, offset) with ``amount`` (0..1) of the turns."""
        frames = {}
        for n in self.order:
            parent, head, _ = self.bones[n]
            r, t = frames.get(parent, (np.eye(3), np.zeros(3)))
            for axis, angle in turns.get(n, []):
                q = rotation(r @ axis, angle * amount)
                p = r @ head + t
                r, t = q @ r, q @ (t - p) + p
            frames[n] = (r, t)
        return frames

    def skin(self, points, weights, frames):
        out = np.zeros_like(points)
        for n, i in self.number.items():
            w = weights[:, i]
            use = w > 1e-5
            if use.any():
                r, t = frames[n]
                out[use] += w[use, None] * (points[use] @ r.T + t)
        return out


def aim(*direction, to=None, twist=0.0):
    """Turn a bone until the head of the bone ``to`` (or its own tail) lies along ``direction`` from it, then roll it by ``twist`` radians."""
    d = np.array(direction, float) / np.linalg.norm(direction)

    def first(r, head, tail):
        return arc(tail - head, d)
    first.to = to
    steps = [first]
    if twist:
        steps.append(lambda r, head, tail: (d, twist))
    return steps


def spin(axis, degrees):
    """Turn a bone about a fixed axis."""
    return [lambda r, head, tail: (axis, math.radians(degrees))]


def about(axis, degrees):
    """Turn a bone about an axis of the resting body, carried along by its parent."""
    return [lambda r, head, tail: (r @ np.asarray(axis, float), math.radians(degrees))]
