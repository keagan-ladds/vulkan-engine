#!/usr/bin/env python3
"""Damage decals for the outpost: a pothole in the dirt road with a puddle in it.

Writes sandbox/assets/textures/decals/pothole_{albedo,height,mask}.png, a texture set for a
ve::DecalProjector with parallax occlusion (Decal::parallaxDepth): nothing about water is in the
engine, the puddle is all in the maps:

    height  R: 1 = the road surface, 0 = the decal's parallaxDepth below. A bowl with a broken rim and
            rubble on its floor, flat where the puddle stands (clamped at the water line).
    albedo  sRGB: the road's own dust, darker and browner inside, wet towards the water, the
            puddle darker still, with the hollow's occlusion painted in (the shader can't know it);
            A fades out round the rim so the road shows.
    mask    linear: G = roughness multiplier (1 dry, lower damp, 0.06 on the water: it mirrors the
            sky), B = metallic 0, A = the albedo's alpha.

No normal map: the decal lights the relief from the height map's own slopes, and the water, flat in
the height map, comes out flat.

    python3 tools/blender/militia/game_decals.py [--size 512] [--seed 7]

Needs numpy and Pillow (no Blender).
"""
from __future__ import annotations

import argparse
import os

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets", "textures", "decals"))

WATER = 0.2           # the puddle's surface: this far up from the deepest point (height map units)
RIM = 0.86            # the wall starts this far out (fraction of the hole's radius)
# The road the potholes sit in: the outpost's dust layer (its texture, tile size and tint, as
# game_outpost.py / the homestead's scene set them), so the decal's colours match it.
DUST = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets", "textures", "homestead",
                                     "yard_dust_albedo.jpg"))
DUST_M = 2.53         # metres the dust texture tiles over
DUST_TINT = np.array([1.46, 1.02, 0.49])
DECAL_M = 1.3         # a typical pothole's width in metres (sets the grain's scale)


def value_noise(size, cells, rng):
    """Smooth noise in 0..1: a random lattice of `cells` x `cells`, interpolated (tiles)."""
    lattice = rng.random((cells, cells))
    t = np.arange(size) * cells / size
    i0 = np.floor(t).astype(int)
    f = t - i0
    f = f * f * (3 - 2 * f)
    i1 = (i0 + 1) % cells
    a = lattice[i0][:, i0] * (1 - f)[None, :] + lattice[i0][:, i1] * f[None, :]
    b = lattice[i1][:, i0] * (1 - f)[None, :] + lattice[i1][:, i1] * f[None, :]
    return a * (1 - f)[:, None] + b * f[:, None]


def fbm(size, rng, base=4, octaves=5):
    out = np.zeros((size, size))
    amp, total = 1.0, 0.0
    for o in range(octaves):
        out += amp * value_noise(size, base * 2 ** o, rng)
        total += amp
        amp *= 0.5
    return out / total


def smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def build(size, seed):
    rng = np.random.default_rng(seed)
    v, u = np.mgrid[0:size, 0:size] / (size - 1) * 2.0 - 1.0     # u right, v down: -1..1
    angle = np.arctan2(v, u)
    # A ragged outline: the radius wobbles with the angle, and small bites come out of the rim.
    radius = 0.62
    for k, amp in ((2, 0.07), (3, 0.05), (5, 0.03), (9, 0.015)):
        radius = radius + amp * np.sin(k * angle + rng.uniform(0, 2 * np.pi))
    edge_noise = fbm(size, rng, base=8, octaves=4)
    d = np.hypot(u, v) / radius + (edge_noise - 0.5) * 0.12      # 1 = the rim

    rubble = fbm(size, rng, base=6, octaves=5)
    # Loose stones on the floor: small, raised, the soil's own colour.
    pebbles = np.zeros((size, size))
    for _ in range(45):
        cx, cy = rng.uniform(-0.55, 0.55, 2)
        r = rng.uniform(0.008, 0.022)
        pebbles = np.maximum(pebbles, np.clip(1.0 - np.hypot(u - cx, v - cy) / r, 0.0, 1.0) ** 0.5)
    # The wall: where it starts wanders round the hole, and its face breaks into steps of
    # crumbled soil, so the rim isn't one even band.
    rim = RIM - 0.14 * fbm(size, rng, base=10, octaves=3)
    steps = np.floor(smoothstep(rim, 1.0, d) * 4 + 0.6 * rubble) / 4
    wall = np.clip(0.55 * smoothstep(rim, 1.0, d) + 0.45 * steps, 0.0, 1.0)  # 0 floor, 1 road
    floor = 0.06 + 0.32 * d / RIM + 0.2 * (rubble - 0.5) + 0.08 * pebbles
    height = np.clip(floor * (1 - wall) + wall, 0.0, 1.0)
    # The crumbled lip just outside the rim: a few millimetres of broken surface.
    lip = smoothstep(1.0, 1.04, d) * (1 - smoothstep(1.06, 1.22, d))
    height = np.clip(height - 0.05 * lip * edge_noise, 0.0, 1.0)
    water = height < WATER
    damp = smoothstep(WATER + 0.15, WATER, height)               # 1 at the water line, 0 well above it
    height = np.maximum(height, WATER)                           # the puddle: flat at its surface

    # Colours (linear 0..1, written as sRGB), all from the road's own dust so the decal
    # blends into it: the dust texture times the terrain layer's tint.
    dust = Image.open(DUST).convert("RGB")
    crop = int(dust.width * DECAL_M / DUST_M)
    dust = np.asarray(dust.crop((0, 0, crop, crop)).resize((size, size), Image.LANCZOS)) / 255.0
    road = np.where(dust <= 0.04045, dust / 12.92, ((dust + 0.055) / 1.055) ** 2.4) * DUST_TINT
    lum = road.mean(axis=2, keepdims=True)
    inside = 1 - smoothstep(0.96, 1.02, d)[..., None]
    # Inside: fresh, darker earth under the dust, browner and wetter towards the water.
    pit = road * np.array([0.62, 0.55, 0.62])                   # earth: a darker, browner dust
    mud = road * np.array([0.40, 0.33, 0.38])
    pit = pit * (1 - damp[..., None]) + mud * damp[..., None]
    stone = road * 0.75 + lum * 0.12
    pit = pit * (1 - pebbles[..., None]) + stone * pebbles[..., None]
    albedo = road * (1 - inside) + pit * inside
    albedo = albedo * (1 - 0.3 * lip[..., None])                         # the broken edge, darker
    albedo = np.where(water[..., None], road * np.array([0.26, 0.22, 0.26]), albedo)
    # The hollow sees less of the sky than the road: the shader can't know that, so its
    # occlusion is painted in, darker the deeper and the nearer the wall.
    cavity = 0.45 + 0.55 * np.sqrt(np.clip(height, 0, 1))
    albedo = albedo * (cavity[..., None] * inside + (1 - inside))
    alpha = 1 - smoothstep(1.0, 1.16, d + 0.1 * (edge_noise - 0.5))   # (the road round it is the road's own)
    alpha = np.clip(alpha, 0, 1)

    roughness = np.where(water, 0.06, 1.0 - 0.45 * damp)
    return height, albedo, alpha, roughness


def srgb(linear):
    linear = np.clip(linear, 0, 1)
    return np.where(linear <= 0.0031308, linear * 12.92, 1.055 * np.power(linear, 1 / 2.4) - 0.055)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--size", type=int, default=512)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--out", default=OUT)
    args = ap.parse_args(argv)
    height, albedo, alpha, roughness = build(args.size, args.seed)
    os.makedirs(args.out, exist_ok=True)
    to8 = lambda a: (np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)
    h = to8(height)
    Image.fromarray(np.dstack([h, h, h]), "RGB").save(os.path.join(args.out, "pothole_height.png"))
    Image.fromarray(np.dstack([to8(srgb(albedo)), to8(alpha)]), "RGBA").save(os.path.join(args.out, "pothole_albedo.png"))
    zero = np.zeros_like(h)
    Image.fromarray(np.dstack([zero, to8(roughness), zero, to8(alpha)]), "RGBA").save(os.path.join(args.out, "pothole_mask.png"))
    print("wrote pothole_{albedo,height,mask}.png (%d px) to %s" % (args.size, args.out))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
