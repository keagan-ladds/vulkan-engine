#!/usr/bin/env python3
"""The savanna's grasses as game tufts: a few cards each, three levels of detail (numpy only).

    import grasses
    grasses.build_mesh("red_oat", lod=0)      # -> plants.Mesh
    grasses.GRASSES                            # name -> Grass (what it is, how tall, how close together)

A tuft is drawn by the hundred thousand, so it is as little as will pass for one: at level 0 three cards
leaning out of a common foot like a funnel (which also covers the ground seen from above) and two crossed
upright ones inside; three cards at level 1; two crossed cards at level 2. Each card shows a whole tuft
baked from scanned blades and seed heads (``sprays.py``), or a scanned tuft. The engine scales a tuft to
the height its ``GrassLayer`` asks for and turns each one at random, so one mesh per grass is enough.
"""
import math
import os
import random
import sys
from dataclasses import dataclass

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import atlas  # noqa: E402,F401
import flora  # noqa: E402,F401
import plants as pl  # noqa: E402
from plants import UP, blade, heading, norm  # noqa: E402


@dataclass
class Grass:
    """One grass: its cards and the figures a ``GrassLayer`` needs."""
    name: str
    latin: str
    about: str
    cards: tuple            # sprite names, used in turn
    height: tuple           # shortest and tallest tuft, metres (GrassLayer minHeight, maxHeight)
    spacing: float          # metres between tufts at full density (GrassLayer spacing)
    lean: float = 0.3       # how far the outer cards lean out, radians
    foot: float = 0.04      # how far from the middle the outer cards stand, as a share of the height
    flat: str = None        # a sprite seen from above, laid on the ground under the tuft (lawn)
    tint: tuple = (1.0, 1.0, 1.0)


GRASSES = {g.name: g for g in (
    Grass("lawn", "Cynodon dactylon, Digitaria macroblephara, Sporobolus ioclados",
          "Grazed lawn: a dense, ankle-high mat of creeping grasses, greener than the tussocks round it.",
          ("tuft_lawn_a", "tuft_lawn_b"), (0.07, 0.14), 0.3, lean=0.5, foot=0.5, flat="tuft_lawn_top", tint=(1.45, 1.3, 0.8)),
    Grass("dry_tussock", "mixed short tussock grasses",
          "The common small dry tussock: a knee-high shock of straw-coloured blades.",
          ("scan_tuft_a", "scan_tuft_c", "scan_tuft_d", "scan_tuft_e", "scan_tuft_b"), (0.22, 0.42), 0.38, lean=0.3, foot=0.12),
    Grass("red_oat", "Themeda triandra",
          "Red oat grass, half of the cover of the mid-grass plains: a tuft of narrow blades under thin stalks "
          "hung with rusty wedge-shaped seed clusters.",
          ("tuft_red_oat_a", "tuft_red_oat_b"), (0.6, 1.0), 0.5, lean=0.28),
    Grass("spear", "Heteropogon contortus",
          "Spear grass: a low spreading tuft whose narrow spikes end in dark awns twisted into tangled tails.",
          ("tuft_spear",), (0.45, 0.75), 0.5, lean=0.32),
    Grass("wire", "Pennisetum mezianum",
          "Wire grass of the clay plains: stiff, branching, half-bare stalks with small bristly heads.",
          ("tuft_wire",), (0.35, 0.55), 0.55, lean=0.3, foot=0.1),
    Grass("dropseed", "Sporobolus pyramidalis",
          "Cat's-tail dropseed: a tough upright tussock with narrow dark seed spikes standing above it.",
          ("tuft_dropseed",), (0.7, 1.05), 0.6, lean=0.22),
    Grass("thatch", "Hyparrhenia filipendula, H. rufa",
          "Thatching grass: head-high and higher, a fountain of long arching blades under loose reddish plumes.",
          ("tuft_thatch_a", "tuft_thatch_b"), (1.5, 2.4), 0.8, lean=0.2),
)}


def build_mesh(name, lod=0, seed=1):
    """The tuft of grass ``name`` as a :class:`plants.Mesh`, standing on the origin at its tallest."""
    g = GRASSES[name]
    rnd = random.Random(seed * 131 + len(name))
    m = pl.Mesh()       # (level 0 of the builders: the levels are made here, by leaving cards out)
    h = g.height[1]
    recs = pl.sprites()
    spin = rnd.uniform(0, 2 * math.pi)

    def card(k, azimuth, lean, out, segs, cols, shade):
        sp = g.cards[k % len(g.cards)]
        width = h * recs[sp]["aspect"]
        d = norm(UP * math.cos(lean) + heading(azimuth) * math.sin(lean))
        base = heading(azimuth) * out * (width if g.flat else h)     # (a mat's cards stand round it: sized by their width)
        col = (g.tint[0] * shade, g.tint[1] * shade, g.tint[2] * shade)
        # the card faces outwards and bends further out towards its top
        blade(m, sp, base, d, heading(azimuth), h, segs=segs, cols=cols, droop=-0.5 * lean, fold=-0.12 if cols > 1 else 0.0, col=col)

    if lod == 0:
        for k in range(3):
            card(k, spin + 2 * math.pi * k / 3, g.lean * rnd.uniform(0.8, 1.2), g.foot, 2, 2, rnd.uniform(0.92, 1.0))
        for k in range(2):
            card(k + 3, spin + 0.5 + math.pi * k / 2, 0.04, -0.0, 2, 1, 0.86)
    elif lod == 1:
        for k in range(3):
            card(k, spin + 2 * math.pi * k / 3, g.lean, g.foot, 1, 1, 0.96)
    else:
        for k in range(2):
            card(k, spin + math.pi * k / 2, 0.03, 0.0, 1, 1, 0.94)
    if g.flat and lod < 2:
        size = h * 3.2
        blade(m, g.flat, np.array([-size * 0.5, 0.0, 0.012]), np.array([1.0, 0.0, 0.06]), UP, size, segs=2 if lod == 0 else 1,
              cols=2 if lod == 0 else 1, droop=0.12, fold=-0.1 if lod == 0 else 0.0, col=g.tint)
    return m


if __name__ == "__main__":
    for name, g in GRASSES.items():
        print(f"{name:12s} {' / '.join(str(build_mesh(name, lod).triangles) for lod in range(3))} triangles, {g.height[0]}-{g.height[1]} m  ({g.latin})")
