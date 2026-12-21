#!/usr/bin/env python3
"""The savanna's grasses as game tufts: a few cards each near by, a few plain broad blades far off (numpy only).

    import grasses
    grasses.build_mesh("red_oat", lod=0)      # -> plants.Mesh
    grasses.GRASSES                            # name -> Grass (what it is, how tall, how close together)

A tuft is drawn by the hundred thousand, so it is as little as will pass for one: at level 0 three cards
leaning out of a common foot like a funnel (which also covers the ground seen from above) and two crossed
upright ones inside; three cards at level 1. Each card shows a whole tuft baked from scanned blades and seed
heads (``sprays.py``), or a scanned tuft, cut out of its texture by alpha.

Far off a card's thin blades are narrower than a pixel and the cut-out breaks them into speckle that crawls as
the camera moves. So levels 2 and 3 have no cards and no cut-out at all: seven, then four plain blades several
times a real blade's width (``FAR`` group, opaque, no texture), fewer and larger shapes that stay whole pixels.
Their colours are the cards' own (the foot's and the tips'), so a field keeps its colour across the switch.

The engine scales a tuft to the height its ``GrassLayer`` asks for and turns each one at random, so one mesh
per grass is enough.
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


#: the material group of the far blades: opaque, no texture, coloured by vertex
FAR = "grass_far"
#: levels of detail of a tuft
LODS = 4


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
    far_height: float = 0.6     # the far blades' tallest, as a share of the card's height (cards end in thin seed stalks)
    far_width: float = 0.09     # a far blade's width at its foot, as a share of the tuft's height
    far_reach: float = 0.45     # how far from the middle the far blades stand, as a share of the card's width


GRASSES = {g.name: g for g in (
    Grass("lawn", "Cynodon dactylon, Digitaria macroblephara, Sporobolus ioclados",
          "Grazed lawn: a dense, ankle-high mat of creeping grasses, greener than the tussocks round it.",
          ("tuft_lawn_a", "tuft_lawn_b"), (0.07, 0.14), 0.3, lean=0.5, foot=0.5, flat="tuft_lawn_top", tint=(1.45, 1.3, 0.8),
          far_height=0.9, far_width=0.9, far_reach=0.5),
    Grass("dry_tussock", "mixed short tussock grasses",
          "The common small dry tussock: a knee-high shock of straw-coloured blades.",
          ("scan_tuft_a", "scan_tuft_c", "scan_tuft_d", "scan_tuft_e", "scan_tuft_b"), (0.22, 0.42), 0.38, lean=0.3, foot=0.12, far_height=0.85, far_width=0.16),
    Grass("red_oat", "Themeda triandra",
          "Red oat grass, half of the cover of the mid-grass plains: a tuft of narrow blades under thin stalks "
          "hung with rusty wedge-shaped seed clusters.",
          ("tuft_red_oat_a", "tuft_red_oat_b"), (0.6, 1.0), 0.5, lean=0.28),
    Grass("spear", "Heteropogon contortus",
          "Spear grass: a low spreading tuft whose narrow spikes end in dark awns twisted into tangled tails.",
          ("tuft_spear",), (0.45, 0.75), 0.5, lean=0.32, far_height=0.65),
    Grass("wire", "Pennisetum mezianum",
          "Wire grass of the clay plains: stiff, branching, half-bare stalks with small bristly heads.",
          ("tuft_wire",), (0.35, 0.55), 0.55, lean=0.3, foot=0.1, far_height=0.7, far_width=0.12, far_reach=0.3),
    Grass("dropseed", "Sporobolus pyramidalis",
          "Cat's-tail dropseed: a tough upright tussock with narrow dark seed spikes standing above it.",
          ("tuft_dropseed",), (0.7, 1.05), 0.6, lean=0.22),
    Grass("thatch", "Hyparrhenia filipendula, H. rufa",
          "Thatching grass: head-high and higher, a fountain of long arching blades under loose reddish plumes.",
          ("tuft_thatch_a", "tuft_thatch_b"), (1.5, 2.4), 0.8, lean=0.2, far_height=0.62, far_width=0.07),
    # the tall grasses: head-high and over, their cards on the "tall" atlas
    Grass("bristle", "Setaria sphacelata",
          "Golden bristle grass: a chest-high tuft under stiff stalks ending in golden, bristly spikes.",
          ("tuft_bristle_a", "tuft_bristle_b"), (1.1, 1.7), 0.6, lean=0.22, far_height=0.55, far_width=0.08),
    Grass("guinea", "Megathyrsus maximus",
          "Guinea grass, in the shade of trees and on the river banks: a head-high, leafy green tuft under open, airy plumes.",
          ("tuft_guinea_a", "tuft_guinea_b"), (1.4, 2.0), 0.8, lean=0.22, far_height=0.6, far_width=0.08),
    Grass("yellow_thatch", "Hyperthelia dissoluta",
          "Yellow thatching grass: stands of straight straw-yellow stalks well over head height, with narrow plumes.",
          ("tuft_yellow_thatch_a", "tuft_yellow_thatch_b"), (2.0, 3.0), 0.9, lean=0.16, far_height=0.5, far_width=0.06),
    Grass("elephant", "Cenchrus purpureus",
          "Elephant grass of the river banks: a green cane-like thicket twice a man's height, with long arching blades.",
          ("tuft_elephant_a", "tuft_elephant_b"), (2.4, 3.4), 1.1, lean=0.18, far_height=0.62, far_width=0.07),
    # the forest's grasses (the jungle scene), green the year round and broad in the blade, on the "forest" atlas
    Grass("basket", "Oplismenus hirtellus",
          "Basket grass: an ankle-high creeping mat of short, broad, wavy leaves over the forest floor.",
          ("tuft_basket_a", "tuft_basket_b"), (0.14, 0.26), 0.34, lean=0.45, foot=0.3, far_height=0.75, far_width=0.5, far_reach=0.45),
    Grass("forest_sedge", "Scleria and Mapania species",
          "Forest sedge: a knee-high fountain of long dark blades arching over to the ground, in damp hollows.",
          ("tuft_sedge_a", "tuft_sedge_b"), (0.4, 0.7), 0.6, lean=0.3, foot=0.1, far_height=0.75, far_width=0.14, far_reach=0.4),
    Grass("forest_grass", "Leptaspis zeylanica, Olyra latifolia",
          "Broad-leaved forest grass: a thigh-high clump of wide, short leaves under thin stalks with narrow spikes.",
          ("tuft_forest_a", "tuft_forest_b"), (0.6, 1.0), 0.7, lean=0.26, far_height=0.5, far_width=0.16, far_reach=0.4),
    Grass("palm_grass", "Setaria megaphylla",
          "Palm grass of gaps and trail sides: a head-high clump of long, broad, pleated leaves like a young palm's.",
          ("tuft_palm_grass_a", "tuft_palm_grass_b"), (1.3, 1.9), 1.0, lean=0.2, far_height=0.62, far_width=0.13, far_reach=0.4),
)}


#: brightens the grass cards for the grass shader, which has no light through the blades to lift them
GAIN = 1.4
_colours = {}


def shade_of(ao):
    """What a card's colour is multiplied by in the game's texture, for its baked occlusion ``ao``: the deep
    parts of a tuft darker, but only by a share of the occlusion (the cards are lit by the sky as a whole)."""
    return (0.7 + 0.3 * ao) * GAIN


def cell_colours(cell):
    """(foot, tip) colours of a grass card, linear RGB. cell: its picture, RGBA 0..1 in sRGB, top row first, as
    the game's texture has it. The mean of what is opaque in the lowest and the highest third of its blades (below
    the seed stalks: rows less than a fifth covered do not count)."""
    cover = (cell[..., 3] > 0.5).mean(axis=1)
    rows = np.nonzero(cover > 0.2)[0]
    top, bottom = (rows.min(), rows.max()) if len(rows) else (0, cell.shape[0] - 1)
    third = max(1, (bottom - top) // 3)

    def mean(r0, r1):
        part = cell[r0:r1]
        opaque = part[..., 3] > 0.5
        c = part[..., :3][opaque].mean(axis=0) if opaque.any() else np.array([0.6, 0.5, 0.3])
        return np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)

    return mean(bottom - third, bottom + 1), mean(top, top + third)


def card_colours(sprite):
    """(foot, tip) colours of baked grass card ``sprite`` as the game's texture will have it (``cell_colours``)."""
    if sprite not in _colours:
        from PIL import Image
        rec = pl.sprites()[sprite]
        src = os.path.join(pl.lv.DEFAULT_OUT, f"{pl.lv.SET}_{rec['atlas']}_")
        im = np.asarray(Image.open(src + "albedo.png").convert("RGBA"), dtype=np.float64) / 255.0
        ao = np.asarray(Image.open(src + "orm.png").convert("RGB"), dtype=np.float64)[..., :1] / 255.0
        im[..., :3] = np.clip(im[..., :3] * shade_of(ao), 0.0, 1.0)      # as export.py writes the cards' texture
        size = im.shape[0]
        u0, v0, u1, v1 = rec["uv"]
        _colours[sprite] = cell_colours(im[int((1.0 - v1) * size):int((1.0 - v0) * size), int(u0 * size):int(u1 * size)])
    return _colours[sprite]


def far_blades(m, g, rnd, count, width_scale, reach, colours):
    """``count`` plain broad blades standing where grass ``g``'s cards stand: each a quad and a triangle,
    wide at the foot and bending out to a point, coloured from the cards' foot to their tips.

    reach: how far from the middle the outermost stands (m). colours: [(foot, tip)] linear RGB, used in turn.
    """
    h = g.height[1]
    spin = rnd.uniform(0, 2 * math.pi)
    for k in range(count):
        foot_col, tip_col = colours[k % len(colours)]
        shade = rnd.uniform(0.88, 1.08)
        foot_col, tip_col = np.asarray(foot_col) * g.tint * shade * 0.8, np.asarray(tip_col) * g.tint * shade
        a = spin + 2 * math.pi * (k + rnd.uniform(-0.3, 0.3)) / count
        out = heading(a)
        base = out * reach * math.sqrt((k + 0.5) / count)
        face = heading(a + rnd.uniform(0.9, 2.2))       # the blade's width lies across this
        side = norm(np.cross(UP, face))
        length = h * g.far_height * rnd.uniform(0.7, 1.0)
        width = h * g.far_width * width_scale * rnd.uniform(0.8, 1.2)
        lean = rnd.uniform(0.1, 0.45)
        mid = base + (UP * math.cos(lean) + out * math.sin(lean)) * length * 0.55
        tip = mid + (UP * math.cos(lean * 2.2) + out * math.sin(lean * 2.2)) * length * 0.45
        mid_col = foot_col * 0.4 + tip_col * 0.6
        v = [m.vert(base - side * width * 0.5, (0.5, 0.0), foot_col), m.vert(base + side * width * 0.5, (0.5, 0.0), foot_col),
             m.vert(mid + side * width * 0.36, (0.5, 0.5), mid_col), m.vert(mid - side * width * 0.36, (0.5, 0.5), mid_col),
             m.vert(tip, (0.5, 1.0), tip_col)]
        m.face(FAR, v[0], v[1], v[2], v[3])
        m.face(FAR, v[3], v[2], v[4])


def build_far(name, lod, colours, half_width, seed=1):
    """Level ``lod`` (2 or 3) of grass ``name``: the far blades alone. colours: [(foot, tip)] of its cards, linear
    RGB; half_width: half the width of a card at the tuft's tallest (m)."""
    g = GRASSES[name]
    rnd = random.Random(seed * 131 + len(name) + 7 * lod)
    m = pl.Mesh()
    if lod == 2:
        far_blades(m, g, rnd, 7, 1.0, 2.0 * half_width * g.far_reach, colours)
    else:
        far_blades(m, g, rnd, 4, 1.9, 2.0 * half_width * g.far_reach * 1.35, colours)
    return m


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

    if lod >= 2:
        return build_far(name, lod, [card_colours(sp) for sp in g.cards], 0.5 * h * recs[g.cards[0]]["aspect"], seed)
    if lod == 0:
        for k in range(3):
            card(k, spin + 2 * math.pi * k / 3, g.lean * rnd.uniform(0.8, 1.2), g.foot, 2, 2, rnd.uniform(0.92, 1.0))
        for k in range(2):
            card(k + 3, spin + 0.5 + math.pi * k / 2, 0.04, -0.0, 2, 1, 0.86)
    else:
        for k in range(3):
            card(k, spin + 2 * math.pi * k / 3, g.lean, g.foot, 1, 1, 0.96)
    if g.flat:
        size = h * 3.2
        blade(m, g.flat, np.array([-size * 0.5, 0.0, 0.012]), np.array([1.0, 0.0, 0.06]), UP, size, segs=2 if lod == 0 else 1,
              cols=2 if lod == 0 else 1, droop=0.12, fold=-0.1 if lod == 0 else 0.0, col=g.tint)
    return m


if __name__ == "__main__":
    for name, g in GRASSES.items():
        print(f"{name:12s} {' / '.join(str(build_mesh(name, lod).triangles) for lod in range(LODS))} triangles, {g.height[0]}-{g.height[1]} m  ({g.latin})")
