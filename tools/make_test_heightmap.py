#!/usr/bin/env python3
"""Writes the big-world test heightmap: sandbox/assets/terrain/bigworld.r16.

An 8 km x 8 km landscape at 2 m (4097 x 4097 samples, raw 16-bit little-endian,
first row at the lowest z): savanna plains around the centre (where the camp
is), rising through ridged hills to mountains near the edges, with a winding
river valley across. Heights are 0..1 of the terrain's heightRange.

Used by sandbox/assets/scenes/bigworld.json (docs/06-world.md, "Imported
heightmaps"; docs/08-world-streaming.md). The file is 32 MB, so it isn't in
git: run this once (needs numpy), then build (the sandbox copies its assets).

    python3 tools/make_test_heightmap.py [--size 4097] [--out path]
"""

import argparse
import os

import numpy as np


def value_noise(n, cells, rng):
    """Smooth value noise on an n x n grid with `cells` lattice cells across."""
    lattice = rng.random((cells + 2, cells + 2))
    t = np.linspace(0.0, cells, n, endpoint=False)
    i = t.astype(np.int64)
    f = t - i
    f = f * f * (3.0 - 2.0 * f)
    # Bilinear on the lattice, separably: rows first, then columns.
    rows = lattice[i] * (1.0 - f)[:, None] + lattice[i + 1] * f[:, None]
    return rows[:, i] * (1.0 - f)[None, :] + rows[:, i + 1] * f[None, :]


def fbm(n, base_cells, octaves, rng, ridged=False):
    total = np.zeros((n, n))
    amp, norm, cells = 1.0, 0.0, base_cells
    for _ in range(octaves):
        v = value_noise(n, cells, rng)
        if ridged:
            v = 1.0 - np.abs(2.0 * v - 1.0)
            v = v * v
        total += v * amp
        norm += amp
        amp *= 0.5
        cells *= 2
    return total / norm


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    here = os.path.dirname(os.path.abspath(__file__))
    parser.add_argument("--size", type=int, default=4097, help="samples per side (8 km at 2 m: 4097)")
    parser.add_argument("--out", default=os.path.join(here, "..", "sandbox", "assets", "terrain", "bigworld.r16"))
    parser.add_argument("--seed", type=int, default=7)
    args = parser.parse_args()

    n = args.size
    rng = np.random.default_rng(args.seed)
    km = 8.0
    coords = (np.arange(n) / (n - 1) - 0.5) * km  # -4 .. 4 km
    x = coords[None, :]
    z = coords[:, None]
    r = np.sqrt(x * x + z * z)

    # Where the land rises: plains within ~1.6 km of the centre, mountains past ~3 km
    # (the edge wanders with noise so it isn't a ring).
    wander = (fbm(n, 6, 3, rng) - 0.5) * 1.6
    rise = np.clip((r + wander - 1.6) / 1.8, 0.0, 1.0)
    rise = rise * rise * (3.0 - 2.0 * rise)

    hills = fbm(n, 12, 6, rng)              # rolling, everywhere
    ridges = fbm(n, 8, 7, rng, ridged=True)  # mountain ridges
    h = 0.012 * hills + rise * (0.08 * hills + 0.82 * ridges * (0.35 + 0.65 * rise))

    # A river valley winding across (south-west to north-east), cut into everything.
    t = np.linspace(-1.0, 1.0, 600)
    path_x = t * 4.2 + 0.55 * np.sin(t * 5.0) - 0.9
    path_z = t * 3.4 + 0.45 * np.cos(t * 4.0 + 1.0) + 1.1
    dist = np.full((n, n), 1e9)
    step = max(1, n // 1024)  # distance on a coarse grid, then upsampled
    cx = coords[::step][None, :]
    cz = coords[::step][:, None]
    coarse = np.full((cz.shape[0], cx.shape[1]), 1e9)
    for px, pz in zip(path_x, path_z):
        coarse = np.minimum(coarse, (cx - px) ** 2 + (cz - pz) ** 2)
    coarse = np.sqrt(coarse)
    idx = np.minimum(np.arange(n) // step, coarse.shape[0] - 1)
    dist = coarse[idx][:, idx]
    valley = np.clip(dist / 0.45, 0.0, 1.0)  # 450 m wide valley sides
    valley = valley * valley * (3.0 - 2.0 * valley)
    floor = 0.004 + 0.01 * hills
    h = floor + (h - floor).clip(min=0.0) * valley

    h = np.clip(h, 0.0, 1.0)
    out = np.round(h * 65535.0).astype("<u2")
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    out.tofile(args.out)
    print(f"{args.out}: {n} x {n}, heights 0..1 (min {h.min():.3f}, max {h.max():.3f}, centre {h[n // 2, n // 2]:.4f})")


if __name__ == "__main__":
    main()
