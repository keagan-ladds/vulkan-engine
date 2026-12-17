#!/usr/bin/env python3
"""Damage decals for the outpost: a pothole in the dirt road with a puddle in it.

Writes sandbox/assets/textures/decals/pothole_{albedo,height,mask}.png, a texture set for a
ve::DecalProjector with parallax occlusion (Decal::parallaxDepth): nothing about water is in the
engine, the puddle is all in the maps:

    height  R: 1 = the road surface, 0 = the decal's parallaxDepth below. A bowl with a broken rim and
            rubble on its floor, flat where the puddle stands (clamped at the water line).
    albedo  sRGB: crumbled edge, dark earth walls, wet mud and gravel, the puddle darker still;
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
    # Loose stones on the floor: round, a few centimetres, raised.
    pebbles = np.zeros((size, size))
    for _ in range(70):
        cx, cy = rng.uniform(-0.6, 0.6, 2)
        r = rng.uniform(0.012, 0.03)
        pebbles = np.maximum(pebbles, np.clip(1.0 - np.hypot(u - cx, v - cy) / r, 0.0, 1.0) ** 0.5)
    floor = 0.06 + 0.32 * d / RIM + 0.2 * (rubble - 0.5) + 0.1 * pebbles
    wall = smoothstep(RIM, 1.0, d)                               # 0 on the floor, 1 on the road
    height = np.clip(floor * (1 - wall) + wall, 0.0, 1.0)
    # The crumbled lip just outside the rim: a few millimetres of broken surface.
    lip = smoothstep(1.0, 1.04, d) * (1 - smoothstep(1.06, 1.22, d))
    height = np.clip(height - 0.05 * lip * edge_noise, 0.0, 1.0)
    water = height < WATER
    damp = smoothstep(WATER + 0.12, WATER, height)               # 1 at the water line, 0 well above it
    height = np.maximum(height, WATER)                           # the puddle: flat at its surface

    # Colours (linear 0..1, written as sRGB).
    road = np.array([0.24, 0.18, 0.12])                          # (only the crumbled lip shows it)
    earth = np.array([0.20, 0.15, 0.10])
    mud = np.array([0.13, 0.10, 0.07])
    gravel = np.array([0.42, 0.40, 0.37])
    grain = fbm(size, rng, base=24, octaves=3)[..., None]
    albedo = road * (0.85 + 0.3 * grain)
    inside = 1 - smoothstep(0.96, 1.02, d)[..., None]
    pit = earth * (0.8 + 0.4 * grain)
    pit = pit * (1 - damp[..., None]) + mud * damp[..., None]
    pit = pit * (1 - pebbles[..., None]) + gravel * (0.8 + 0.4 * grain) * pebbles[..., None]
    albedo = albedo * (1 - inside) + pit * inside
    albedo = albedo * (1 - 0.35 * lip[..., None])                        # the broken edge, darker
    albedo = np.where(water[..., None], mud * 0.55 * (0.9 + 0.2 * grain), albedo)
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
