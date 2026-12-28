#!/usr/bin/env python3
"""The outpost's checkpoint road sign: a retro-reflective plate on two steel posts.

Writes, under sandbox/assets/:
    models/militia/road_sign.gltf (+ .bin)     road_sign_LOD0 (plate and posts), road_sign_COL (a box)
    models/militia/tex/road_sign_face_albedo.png  the face: white sheeting, red border, black lettering,
                                               road dust from below, bullet holes with rust streaks
    models/militia/tex/road_sign_face_mask.png    the retro-reflection mask (StandardMaterial::
                                               setRetroReflectionMask): R = hexagonal prism cells (8 mm)
                                               dulled by the dust, 0 at the holes, rust, bolts and the
                                               black lettering (ink printed over the sheeting);
                                               G = a hue offset per cell for the rainbow
    materials/militia/militia_road_sign_face.material   retro-reflective sheeting
    materials/militia/militia_road_sign_steel.material  galvanised posts and plate back

The mask is one image across the face (not a repeating tile), so the cells and the damage share it.
Invented content: the "Ridge Volunteers" (RV-7) checkpoint, no real signs or agencies.

    python3 tools/blender/militia/game_sign.py

Needs numpy and Pillow (no Blender).
"""
from __future__ import annotations

import json
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))

PLATE_W, PLATE_H, PLATE_T = 0.90, 0.75, 0.012   # m
PLATE_BOTTOM = 1.20                              # m above the ground
POST = 0.05                                      # square tube, m
POST_X = 0.30                                    # either side of the middle
POST_TOP, POST_BURIED = 1.90, 0.40               # m
CELL_M = 0.008                                   # prism cell across its flats, m
TEX = 1024                                       # face texture size (px; the plate's aspect is in the UVs)
FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
RED = (178, 24, 30)
SEED = 11


# ------------------------------------------------------------------------------------- textures
def _font(size):
    try:
        return ImageFont.truetype(FONT, size)
    except OSError:
        return ImageFont.load_default()


def _hex_cells(w, h, cell_px, rng):
    """Pointy-top hexagons `cell_px` across their flats: (edge 0..1: 1 inside a cell, 0 on its
    seam; a random 0..1 per cell)."""
    r = cell_px / math.sqrt(3.0)                        # centre to corner
    y, x = np.mgrid[0:h, 0:w].astype(np.float64)
    best = np.full((h, w), 1e9)
    second = np.full((h, w), 1e9)
    ident = np.zeros((h, w), np.int64)
    row = np.floor(y / (1.5 * r)).astype(np.int64)
    for dj in (-1, 0, 1, 2):
        j = row + dj
        cy = j * 1.5 * r
        shift = (j & 1) * 0.5
        col = np.floor(x / cell_px - shift).astype(np.int64)
        for di in (-1, 0, 1, 2):
            i = col + di
            cx = (i + shift) * cell_px
            d = np.hypot(x - cx, y - cy)
            closer = d < best
            second = np.where(closer, best, np.minimum(second, d))
            ident = np.where(closer, i * 7919 + j * 104729, ident)
            best = np.where(closer, d, best)
    edge = np.clip((second - best - 0.3) / 0.9, 0.0, 1.0)  # (second - best: twice the distance to the seam)
    phase = (np.sin(ident * 12.9898) * 43758.5453) % 1.0
    return edge, phase


def face_textures():
    rng = np.random.default_rng(SEED)
    # Drawn at the plate's aspect, then stretched to a square texture (the UVs squash it back).
    w, h = TEX, int(round(TEX * PLATE_H / PLATE_W))
    img = Image.new("RGB", (w, h), (236, 236, 230))
    d = ImageDraw.Draw(img)
    px = w / PLATE_W                                    # pixels per metre
    b = int(0.035 * px)                                 # the red border
    d.rounded_rectangle((b // 2, b // 2, w - 1 - b // 2, h - 1 - b // 2), radius=int(0.05 * px), outline=RED, width=b)

    def centred(text, y, size, fill):
        f = _font(size)
        tw = d.textlength(text, font=f)
        d.text(((w - tw) / 2, y), text, font=f, fill=fill)

    centred("CHECKPOINT", int(0.07 * px), int(0.11 * px), (20, 20, 22))
    band = (int(0.07 * px), int(0.25 * px), w - int(0.07 * px), int(0.48 * px))
    d.rectangle(band, fill=RED)
    centred("STOP", int(0.265 * px), int(0.19 * px), (240, 240, 236))
    centred("AT THE BARRIER", int(0.53 * px), int(0.075 * px), (20, 20, 22))
    centred("RV-7", h - int(0.105 * px), int(0.04 * px), (40, 40, 44))

    albedo = np.asarray(img).astype(np.float64) / 255.0
    # The black legend is opaque ink printed over the sheeting: it sends nothing back.
    ink = np.clip((0.35 - albedo.max(axis=2)) / 0.15, 0.0, 1.0)
    yy, xx = np.mgrid[0:h, 0:w] / np.array([h, w])[:, None, None]
    # Road dust thrown up from below: an uneven orange film, heavier near the bottom edge.
    noise = np.asarray(Image.fromarray((rng.random((h // 16, w // 16)) * 255).astype(np.uint8)).resize((w, h), Image.BICUBIC)) / 255.0
    dust = np.clip((yy - 0.45) / 0.55, 0, 1) ** 1.6 * (0.55 + 0.6 * noise)
    dust = np.clip(dust + 0.12 * noise, 0, 1)
    dust_colour = np.array([0.72, 0.52, 0.34])
    albedo = albedo * (1 - 0.6 * dust[..., None]) + dust_colour * 0.6 * dust[..., None]

    # Bolts (one per post, top and bottom) and three bullet holes with rust running down from them.
    dead = np.zeros((h, w))                              # where the sheeting doesn't reflect
    rust = np.zeros((h, w))
    for bx in (0.5 - POST_X / PLATE_W, 0.5 + POST_X / PLATE_W):
        for by in (0.29, 0.88):                        # (above the red band; below the lettering)
            r = np.hypot(xx * w - bx * w, yy * h - by * h)
            head = np.clip(1 - r / (0.012 * px), 0, 1)
            albedo = np.where(head[..., None] > 0, np.array([0.55, 0.56, 0.57]) * (0.8 + 0.4 * head[..., None]), albedo)
            dead = np.maximum(dead, np.clip(head * 4, 0, 1))
    for hx, hy in ((0.22, 0.30), (0.71, 0.62), (0.80, 0.18)):
        r = np.hypot(xx * w - hx * w, yy * h - hy * h) / px          # metres from the hole
        hole = r < 0.006
        chip = (r < 0.014) & ~hole
        streak = np.clip(1 - np.abs(xx * w - hx * w) / (0.008 * px), 0, 1) * np.clip(1 - (yy - hy) * h / (0.16 * px), 0, 1) * (yy > hy)
        streak *= 0.5 + 0.5 * noise
        rust = np.maximum(rust, streak)
        albedo = np.where(chip[..., None], np.array([0.62, 0.62, 0.63]), albedo)     # bare steel round it
        albedo = np.where(hole[..., None], np.array([0.03, 0.03, 0.03]), albedo)
        dead = np.maximum(dead, (r < 0.016).astype(np.float64))
    albedo = albedo * (1 - 0.55 * rust[..., None]) + np.array([0.45, 0.22, 0.08]) * 0.55 * rust[..., None]

    edge, phase = _hex_cells(w, h, CELL_M * px, rng)
    retro = edge * (1 - 0.75 * dust) * (1 - rust) * (1 - dead) * (1 - ink)

    to8 = lambda a: (np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)
    albedo_img = Image.fromarray(to8(albedo)).resize((TEX, TEX), Image.LANCZOS)
    mask = np.dstack([to8(retro), to8(phase), np.zeros((h, w), np.uint8), np.full((h, w), 255, np.uint8)])
    mask_img = Image.fromarray(mask, "RGBA").resize((TEX, TEX), Image.BILINEAR)
    return albedo_img, mask_img


# ---------------------------------------------------------------------------------------- model
def _box(x0, x1, y0, y1, z0, z1, skip_front=False):
    """A box's faces (positions, normals, uvs, indices), its +z face left out if `skip_front`."""
    faces = [((1, 0, 0), [(x1, y0, z1), (x1, y0, z0), (x1, y1, z0), (x1, y1, z1)]),
             ((-1, 0, 0), [(x0, y0, z0), (x0, y0, z1), (x0, y1, z1), (x0, y1, z0)]),
             ((0, 1, 0), [(x0, y1, z1), (x1, y1, z1), (x1, y1, z0), (x0, y1, z0)]),
             ((0, -1, 0), [(x0, y0, z0), (x1, y0, z0), (x1, y0, z1), (x0, y0, z1)]),
             ((0, 0, -1), [(x1, y0, z0), (x0, y0, z0), (x0, y1, z0), (x1, y1, z0)])]
    if not skip_front:
        faces.append(((0, 0, 1), [(x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]))
    return _quads(faces)


def _quads(faces):
    pos, nrm, uv, idx = [], [], [], []
    for n, corners in faces:
        base = len(pos)
        pos += corners
        nrm += [n] * 4
        uv += [(0, 1), (1, 1), (1, 0), (0, 0)]          # (bottom-left, bottom-right, top-right, top-left)
        idx += [base, base + 1, base + 2, base, base + 2, base + 3]
    return pos, nrm, uv, idx


def _merge(*parts):
    pos, nrm, uv, idx = [], [], [], []
    for p, n, u, i in parts:
        base = len(pos)
        pos += p; nrm += n; uv += u; idx += [base + k for k in i]
    return pos, nrm, uv, idx


def model():
    """(LOD0 primitives [(geometry, material index)], COL geometry). Model axes: x right, y up, z to the front."""
    y0, y1 = PLATE_BOTTOM, PLATE_BOTTOM + PLATE_H
    hw = PLATE_W / 2
    face = _quads([((0, 0, 1), [(-hw, y0, PLATE_T), (hw, y0, PLATE_T), (hw, y1, PLATE_T), (-hw, y1, PLATE_T)])])
    steel = _merge(_box(-hw, hw, y0, y1, 0.0, PLATE_T, skip_front=True),
                   *[_box(x - POST / 2, x + POST / 2, -POST_BURIED, POST_TOP, -POST, 0.0) for x in (-POST_X, POST_X)])
    col = _box(-hw, hw, 0.0, POST_TOP, -POST, PLATE_T)
    return [(face, 0), (steel, 1)], col


def write_gltf(path, prims, col, materials):
    blob = bytearray()
    views, accessors = [], []

    def add(data, kind, ctype, count, target, minmax=None):
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data), "target": target})
        blob.extend(data)
        a = {"bufferView": len(views) - 1, "componentType": ctype, "count": count, "type": kind}
        if minmax:
            a["min"], a["max"] = minmax
        accessors.append(a)
        return len(accessors) - 1

    def primitive(geom, material):
        pos, nrm, uv, idx = geom
        p = np.asarray(pos, np.float32)
        attrs = {"POSITION": add(p.tobytes(), "VEC3", 5126, len(p), 34962, (p.min(0).tolist(), p.max(0).tolist())),
                 "NORMAL": add(np.asarray(nrm, np.float32).tobytes(), "VEC3", 5126, len(p), 34962),
                 "TEXCOORD_0": add(np.asarray(uv, np.float32).tobytes(), "VEC2", 5126, len(p), 34962)}
        out = {"attributes": attrs, "indices": add(np.asarray(idx, np.uint32).tobytes(), "SCALAR", 5125, len(idx), 34963)}
        if material is not None:
            out["material"] = material
        return out

    meshes = [{"name": "road_sign_COL", "primitives": [primitive(col, None)]},
              {"name": "road_sign_LOD0", "primitives": [primitive(g, m) for g, m in prims]}]
    gltf = {"asset": {"version": "2.0", "generator": "game_sign.py"},
            "scene": 0, "scenes": [{"nodes": [0, 1]}],
            "nodes": [{"mesh": 0, "name": "road_sign_COL"}, {"mesh": 1, "name": "road_sign_LOD0"}],
            "meshes": meshes,
            "materials": [{"name": name, "extras": {"material": "materials/militia/%s.material" % name},
                           "pbrMetallicRoughness": {"baseColorFactor": [0.8, 0.8, 0.8, 1.0]}} for name in materials],
            "buffers": [{"byteLength": len(blob), "uri": os.path.basename(path)[:-5] + ".bin"}],
            "bufferViews": views, "accessors": accessors}
    with open(path[:-5] + ".bin", "wb") as f:
        f.write(bytes(blob))
    with open(path, "w") as f:
        json.dump(gltf, f, indent=1)
        f.write("\n")


def main():
    tex = os.path.join(ASSETS, "models", "militia", "tex")
    mats = os.path.join(ASSETS, "materials", "militia")
    os.makedirs(tex, exist_ok=True)
    albedo, mask = face_textures()
    albedo.save(os.path.join(tex, "road_sign_face_albedo.png"))
    mask.save(os.path.join(tex, "road_sign_face_mask.png"))
    face = {"version": 1, "mode": "Opaque", "albedo": "models/militia/tex/road_sign_face_albedo.png",
            "roughness": 0.45, "metallic": 0.0,
            # Prismatic sheeting: the cells are in the mask (one image across the face: tiling 1).
            "retroReflection": 300.0, "retroSpread": 1.0, "retroRainbow": 0.5,
            "retroMask": "models/militia/tex/road_sign_face_mask.png", "retroMaskTiling": 1.0}
    steel = {"version": 1, "mode": "Opaque", "baseColor": [0.5, 0.51, 0.52, 1.0], "roughness": 0.55, "metallic": 0.85}
    for name, m in (("militia_road_sign_face", face), ("militia_road_sign_steel", steel)):
        with open(os.path.join(mats, name + ".material"), "w") as f:
            json.dump(m, f, indent=2)
            f.write("\n")
    prims, col = model()
    write_gltf(os.path.join(ASSETS, "models", "militia", "road_sign.gltf"), prims, col,
               ["militia_road_sign_face", "militia_road_sign_steel"])
    print("wrote models/militia/road_sign.gltf, its face textures and materials under", ASSETS)


if __name__ == "__main__":
    main()
