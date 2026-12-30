#!/usr/bin/env python3
"""Paints the world builder's example layout: sandbox/assets/worlds/erosion_example/layout/.

A stand-in for a hand-painted map (docs/28-world-builder.md, section 5), made
to judge the erosion on: mountains in the north and east, a massif in the
west, a high plateau in the south-east with a steep edge, and plains between
them that fall to a bay in the south-west. Only broad brush strokes: every
valley, ridge and gully in the baked world comes from veworld.

It is an example, not the game's map. The images are committed (small); this
script is how they were made. Needs numpy and Pillow.

    python3 tools/make_example_layout.py
"""

import pathlib

import numpy as np
from PIL import Image

SIDE = 513  # 16 m per pixel on 8192 m
LOW, HIGH = -50.0, 950.0  # world.json's heightRange
OUT = pathlib.Path(__file__).resolve().parent.parent / "sandbox/assets/worlds/erosion_example/layout"

# Kilometres from the middle of the map: x to the east, z to the south.
AXIS = np.linspace(-4.096, 4.096, SIDE)
X, Z = np.meshgrid(AXIS, AXIS)


def smooth(lo, hi, v):
    t = np.clip((v - lo) / (hi - lo), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def stroke(points, width):
    """1 along a line through `points` (km), falling softly to 0 at `width` km."""
    best = np.full((SIDE, SIDE), 1e9)
    for (ax, az), (bx, bz) in zip(points, points[1:]):
        dx, dz = bx - ax, bz - az
        t = np.clip(((X - ax) * dx + (Z - az) * dz) / (dx * dx + dz * dz), 0.0, 1.0)
        best = np.minimum(best, np.hypot(X - ax - t * dx, Z - az - t * dz))
    return 1.0 - smooth(0.0, width, best)


def main():
    # Plains rising from the bay in the south-west to the north-east.
    inland = (X - Z) / 2.0 ** 0.5 + 3.4  # km from the shore line
    h = 14.0 + 26.0 * np.clip(inland, 0.0, 9.0)
    mountains = stroke([(-2.2, -4.6), (0.2, -3.0), (2.0, -2.6), (3.6, -1.0), (4.6, 0.4)], 2.1)
    peaks = stroke([(-0.4, -3.5), (1.8, -3.1), (3.5, -1.7)], 1.0)
    massif = stroke([(-3.1, -1.7), (-2.3, -0.7), (-2.0, 0.1)], 1.25)
    plateau = smooth(-0.25, 0.25, 1.7 - np.hypot((X - 3.0) * 0.8, Z - 3.1))
    hills = stroke([(-0.2, 1.7), (0.9, 2.3)], 0.9)
    h = h + 430.0 * mountains + 170.0 * peaks + 300.0 * massif + 95.0 * hills
    h = np.where(plateau > 0.0, h + (np.maximum(h, 285.0) - h) * plateau, h)
    # The bay.
    h = h + (-28.0 - h) * smooth(0.12, -0.45, inland + 0.25 * np.sin(2.2 * (X + Z)))

    # Half-metre steps, as a painting would have: they keep the file small and the baker smooths them.
    h = np.round(np.clip(h, LOW, HIGH) * 2.0) / 2.0
    biomes = np.full((SIDE, SIDE), 1, np.uint8)
    biomes[plateau > 0.5] = 3
    biomes[(mountains > 0.35) | (massif > 0.35)] = 2

    OUT.mkdir(parents=True, exist_ok=True)
    grey = np.round((h - LOW) / (HIGH - LOW) * 65535.0).astype(np.uint16)
    Image.fromarray(grey).save(OUT / "elevation.png", optimize=True)
    Image.fromarray(biomes).save(OUT / "biomes.png", optimize=True)
    for name in ("elevation.png", "biomes.png"):
        print(f"wrote {OUT / name} ({(OUT / name).stat().st_size / 1024:.0f} KB)")


if __name__ == "__main__":
    main()
