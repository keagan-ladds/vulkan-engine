#!/usr/bin/env python3
"""Bakes the savanna's twig sprays and grass tufts to texture cards (Blender, Cycles).

    python3 sprays.py [names ...] [--scale 1.0] [--no-atlas]

A thorn tree's crown and a grass tuft are far too fine to draw leaf by leaf in a game. Each is modelled
here in full (every leaf, thorn, blade and seed head a small mesh from the atlases' single sprites) and
rendered with the jungle's baker (``../jungle/bake.py``) into a colour, a normal and an occlusion picture
that ``atlas.py`` packs beside the single sprites. The game meshes then carry each as one card.

Twig sprays lie flat and are seen from above (+Y is up the card). Grass tufts stand up the card and are
seen from the side (+Y is up, +Z towards the camera). ``SUBJECTS`` lists them: builder, seed, card size in
metres, pixels per metre.
"""
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import atlas  # noqa: E402,F401  (points the jungle tools at the savanna set)
import flora  # noqa: E402,F401  (the savanna's barks)
import bake  # noqa: E402
import plants as pl  # noqa: E402
from plants import UP, arc, blade, heading, norm, rot, side_of, tube  # noqa: E402

Y = np.array([0.0, 1.0, 0.0])


# -------------------------------------------------------------------------------------------- twig sprays


def twigs(rnd, length, levels=2, kink=0.22, side_gap=(0.06, 0.1), side_len=(0.5, 0.8), side_angle=(40, 72), r0=0.006, step=0.045):
    """A flat branching twig from the origin up +Y: ``[(points, radius at start, radius at end)]``.

    kink: how far it zigzags from node to node, radians. side_gap: metres between side twigs.
    side_len: a side twig's length as a share of its parent's. levels: how often side twigs branch again.
    """
    out = []

    def grow(start, d, length, r, level):
        pts = [np.asarray(start, dtype=np.float64)]
        t = norm(np.asarray(d, dtype=np.float64))
        n = max(3, int(length / step))
        seg = length / n
        dist, nxt, side = 0.0, rnd.uniform(*side_gap) * (0.9 if level == 0 else 0.7), rnd.choice((-1, 1))
        for k in range(n):
            t = norm(rot(t, UP, rnd.uniform(-kink, kink) * 0.5 + (kink if k % 2 else -kink) * 0.6) + UP * rnd.uniform(-0.03, 0.03))
            pts.append(pts[-1] + t * seg)
            dist += seg
            if level < levels and dist >= nxt and k < n - 1:
                ang = math.radians(rnd.uniform(*side_angle)) * side
                grow(pts[-1], rot(t, UP, ang), length * rnd.uniform(*side_len) * (1.0 - 0.55 * k / n), r * 0.62, level + 1)
                side, nxt = -side, dist + rnd.uniform(*side_gap)
        out.append((pts, r, r * 0.35))

    grow((0.0, 0.0, 0.0), (rnd.uniform(-0.08, 0.08), 1.0, 0.02), length, r0, 0)
    return out


def nodes(net, gap, rnd, skip_start=0.04):
    """Points along the twigs of ``net`` every ``gap`` metres: ``[(point, direction, side)]``."""
    out = []
    for pts, _r0, _r1 in net:
        dist, nxt, side = 0.0, skip_start + rnd.uniform(0, gap), rnd.choice((-1, 1))
        for a, b in zip(pts, pts[1:]):
            seg = float(np.linalg.norm(b - a))
            while nxt <= dist + seg:
                out.append((a + (b - a) * ((nxt - dist) / seg), norm(b - a), side))
                side, nxt = -side, nxt + gap * rnd.uniform(0.8, 1.2)
            dist += seg
    return out


def wood(m, net, group, sprite=None, tile=0.1, col=(1.0, 1.0, 1.0)):
    """The twigs of ``net`` as thin tubes (a sprite strip of a leaf atlas, or bark)."""
    for pts, r0, r1 in net:
        radii = [r0 + (r1 - r0) * k / (len(pts) - 1) for k in range(len(pts))]
        tube(m, pts, radii, group, sides=5, sprite=sprite, tile=tile, col=col)


def flat(d, rnd, lift=0.12):
    """``d`` with a little random lift out of the card's plane."""
    return norm(np.array([d[0], d[1], rnd.uniform(-lift, lift)]))


def spray_thorn(m, rnd, leaves=("feather_a", "feather_b"), leaf_len=(0.036, 0.05), per_node=(3, 4), gap=0.024, length=0.82,
                thorn=(0.02, 0.045), thorn_share=0.4, twig="twig_grey", pods=0, puffs=0, gall_share=0.0, levels=2, tint=(1.0, 1.0, 1.0),
                bare=0.0, side_len=(0.5, 0.8), side_gap=(0.06, 0.1)):
    """The end of a thorn tree's branch: zigzag twigs, a tuft of small feather leaves and a pair of white
    thorns at every node.

    gall_share: nodes whose thorns grow out of a swollen bulb (whistling thorn). bare: share of the nodes
    left without leaves (a dry-season spray). pods, puffs: seed pods and flower balls to hang on it.
    """
    net = twigs(rnd, length, levels=levels, side_len=side_len, side_gap=side_gap)
    wood(m, net, "leaf_thorn", sprite=twig)
    where = nodes(net, gap, rnd)
    for p, t, side in where:
        if rnd.random() < thorn_share or rnd.random() < gall_share:
            galled = rnd.random() < gall_share
            if galled:
                size = rnd.uniform(0.028, 0.042)
                blade(m, rnd.choice(("gall_a", "gall_b")), p - Y * size * 0.5 + UP * 0.004, Y, UP, size, segs=1, cols=1, droop=0.0, fold=0.0)
            for s in (-1, 1):
                d = flat(rot(t, UP, s * math.radians(rnd.uniform(55, 85))), rnd)
                blade(m, "thorn", p + UP * 0.003, d, UP, rnd.uniform(*thorn) * (1.5 if galled else 1.0), segs=1, cols=1, droop=0.0, fold=0.0,
                      width_scale=2.2)
        if rnd.random() < bare:
            continue
        for _ in range(rnd.randint(*per_node)):
            d = flat(rot(t, UP, side * math.radians(rnd.uniform(15, 120)) * rnd.choice((1, 1, -0.6))), rnd, 0.2)
            c = pl.leaf_tint(rnd, 1.0, spread=0.13)
            col = (c[0] * tint[0], c[1] * tint[1], c[2] * tint[2])
            blade(m, rnd.choice(leaves), p + UP * rnd.uniform(0.002, 0.012), d, UP, rnd.uniform(*leaf_len), segs=2, cols=2,
                  droop=rnd.uniform(-0.2, 0.4), fold=rnd.uniform(0.0, 0.25), twist=rnd.uniform(-0.3, 0.3), col=col)
    for _ in range(pods):
        p, t, side = rnd.choice(where)
        blade(m, "pod", p + UP * 0.015, flat(rot(t, UP, side * 1.3), rnd), UP, rnd.uniform(0.04, 0.055), segs=1, cols=1, droop=0.0, fold=0.0)
    for _ in range(puffs):
        p, t, side = rnd.choice(where)
        blade(m, "puff_cream" if puffs < 40 else "puff_yellow", p + UP * 0.018, flat(rot(t, UP, side * 1.0), rnd), UP, rnd.uniform(0.011, 0.016),
              segs=1, cols=1, droop=0.0, fold=0.0)


def spray_leafy(m, rnd, leaves, leaf_len, gap=0.035, length=0.58, levels=1, per_node=(1, 1), paired=False, spine=None, twig_group="bark_twig",
                twig_sprite=None, twig_col=(1.0, 1.0, 1.0), turned=0.0, turned_tint=(1.5, 0.82, 0.4), tint=(1.0, 1.0, 1.0), spread=(45, 80),
                wave=0.04, droop=(0.0, 0.5), side_len=(0.5, 0.8), dry=(), dry_share=0.0, kink=0.12, r0=0.005):
    """A twig of a broad-leaved tree or shrub: one leaf (or a pair) at every node.

    turned: share of the leaves in their dry-season colour (``turned_tint`` times the leaf).
    spine: (sprite, length range) for a single long spine at the nodes. dry: sprites of dead leaves,
    used for ``dry_share`` of them.
    """
    net = twigs(rnd, length, levels=levels, kink=kink, side_len=side_len, r0=r0)
    wood(m, net, twig_group, sprite=twig_sprite, col=twig_col)
    for p, t, side in nodes(net, gap, rnd):
        if spine and rnd.random() < 0.7:
            d = flat(rot(t, UP, -side * math.radians(rnd.uniform(50, 80))), rnd)
            blade(m, spine[0], p + UP * 0.003, d, UP, rnd.uniform(*spine[1]), segs=1, cols=1, droop=0.0, fold=0.0, width_scale=2.0)
        sides = (side, -side) if paired else (side,)
        for s in sides:
            for _ in range(rnd.randint(*per_node)):
                d = flat(rot(t, UP, s * math.radians(rnd.uniform(*spread))), rnd, 0.18)
                c = pl.leaf_tint(rnd, 1.0, spread=0.1)
                k = turned_tint if rnd.random() < turned else (1.0, 1.0, 1.0)
                col = (c[0] * tint[0] * k[0], c[1] * tint[1] * k[1], c[2] * tint[2] * k[2])
                sp = rnd.choice(dry) if dry and rnd.random() < dry_share else rnd.choice(leaves)
                blade(m, sp, p + UP * rnd.uniform(0.0, 0.02), d, UP + side_of(d) * rnd.uniform(-0.3, 0.3), rnd.uniform(*leaf_len), segs=4, cols=2,
                      droop=rnd.uniform(*droop), fold=rnd.uniform(0.05, 0.22), twist=rnd.uniform(-0.3, 0.3), wave=wave, col=col)


def spray_feathered(m, rnd, leaflets, leaf_len=(0.28, 0.36), leaflet_len=(0.075, 0.1), pairs=4, count=6, tint=(0.8, 0.9, 0.8)):
    """A sausage tree's twig end: big feather leaves standing round it, each of ``pairs`` leaflets and one at the tip."""
    pts, _ = arc((0, 0, 0), (rnd.uniform(-0.1, 0.1), 1, 0.02), 0.34, 0.1, 3, toward=(1, 0, 0))
    tube(m, pts, [0.009, 0.008, 0.007, 0.006], "bark_twig", sides=6, tile=0.1)
    tip = pts[-1]
    for k in range(count):
        ang = math.radians(-110 + 220 * (k + rnd.uniform(-0.25, 0.25)) / (count - 1))
        d = norm(np.array([math.sin(ang), math.cos(ang), rnd.uniform(-0.04, 0.1)]))
        length = rnd.uniform(*leaf_len)
        rib, _ = arc(tip - Y * 0.05 * rnd.random(), d, length, 0.12, 6, toward=(0, 0, -1))
        tube(m, rib, [0.0035 - 0.0003 * i for i in range(7)], "bark_twig", sides=4, tile=0.1, col=(1.1, 1.3, 0.7))
        for i in range(pairs + 1):
            f = 0.28 + 0.72 * i / pairs
            seg = min(5, int(f * 6))
            at = rib[seg] + (rib[seg + 1] - rib[seg]) * (f * 6 - seg)
            axis = norm(rib[seg + 1] - rib[seg])
            for s in ((0,) if i == pairs else (-1, 1)):
                out = flat(rot(axis, UP, s * math.radians(rnd.uniform(55, 75))), rnd, 0.15)
                c = pl.leaf_tint(rnd, 1.0, spread=0.09)
                blade(m, rnd.choice(leaflets), at + UP * (0.004 + 0.003 * k), out, UP, rnd.uniform(*leaflet_len), segs=4, cols=2,
                      droop=rnd.uniform(0.0, 0.4), fold=rnd.uniform(0.05, 0.2), wave=0.04, col=(c[0] * tint[0], c[1] * tint[1], c[2] * tint[2]))


def spray_spurs(m, rnd, leaflets, length=0.5, leaf_len=(0.03, 0.045), tint=(1.0, 1.0, 0.9)):
    """A corkwood's twig: stiff and stubby, with knots of small three-part leaves on short spurs."""
    net = twigs(rnd, length, levels=1, kink=0.1, side_gap=(0.08, 0.14), side_len=(0.25, 0.45), side_angle=(55, 80), r0=0.008, step=0.05)
    wood(m, net, "bark_twig", tile=0.1, col=(1.15, 1.12, 1.05))
    for p, t, side in nodes(net, 0.045, rnd):
        out = flat(rot(t, UP, side * math.radians(rnd.uniform(60, 100))), rnd)
        for _ in range(rnd.randint(2, 3)):       # leaves on the spur
            stalk = flat(rot(out, UP, rnd.uniform(-0.9, 0.9)), rnd, 0.25)
            hub = p + stalk * rnd.uniform(0.012, 0.03) + UP * rnd.uniform(0.0, 0.012)
            c = pl.leaf_tint(rnd, 1.0, spread=0.12)
            col = (c[0] * tint[0], c[1] * tint[1], c[2] * tint[2])
            for a, scale in ((0.0, 1.0), (0.85, 0.7), (-0.85, 0.7)):
                blade(m, rnd.choice(leaflets), hub, flat(rot(stalk, UP, a), rnd), UP, rnd.uniform(*leaf_len) * scale, segs=3, cols=2,
                      droop=rnd.uniform(0.0, 0.3), fold=rnd.uniform(0.05, 0.25), col=col)


# ------------------------------------------------------------------------------------------- grass tufts

#: takes the straw stalk sprite to the green of a forest grass's stem
GREEN_STEM = (0.55, 0.85, 0.5)
BLADES = ("blade_a", "blade_b", "blade_c", "blade_d", "blade_e", "blade_f", "blade_g", "blade_h")


def tuft(m, rnd, blades=60, sprites=BLADES, length=(0.3, 0.5), radius=0.1, spread=0.85, droop=(0.3, 1.1), width=0.42, culms=0,
         culm_h=(0.7, 0.9), heads=(), head_len=(0.12, 0.16), culm="culm", culm_lean=0.25, tint=(1.0, 1.0, 1.0), heads_per_culm=1, culm_r=0.0022, branchy=False,
         culm_tint=(1.0, 1.0, 1.0)):
    """A grass tuft standing on the origin, for a side-on bake: blades fanning out of a tight base, and
    ``culms`` seed stalks above them, each ending in a seed head.

    spread: the furthest a blade leans out from upright, radians. droop: how far blades arch over.
    width: blade width against the scanned sprite's. heads: seed head sprites. branchy: stalks fork
    half-way up, each fork with its own head (wire grass). culm_tint: multiplies the stalks' straw colour.
    """
    def faces_camera(direction):
        """A blade's upper side: towards the camera, turned at random about the blade."""
        n = UP - direction * float(np.dot(UP, direction))
        return rot(norm(n), direction, rnd.uniform(-1.25, 1.25))

    for k in range(blades):
        a = rnd.uniform(0, 2 * math.pi)
        r = radius * math.sqrt(rnd.random())
        out = np.array([math.cos(a), 0.0, math.sin(a)])
        lean = spread * rnd.random() ** 0.7
        d = norm(Y * math.cos(lean) + out * math.sin(lean))
        shade = 0.6 + 0.4 * rnd.random()
        c = pl.leaf_tint(rnd, 1.0, spread=0.12)
        col = (c[0] * tint[0] * shade, c[1] * tint[1] * shade, c[2] * tint[2] * shade)
        blade(m, rnd.choice(sprites), np.array([out[0] * r, 0.0, out[2] * r * 0.6]), d, faces_camera(d), rnd.uniform(*length), segs=6, cols=2,
              droop=rnd.uniform(*droop) * rnd.choice((1, 1, 1, -0.3)), fold=rnd.uniform(-0.3, 0.3), twist=rnd.uniform(-1.6, 1.6),
              width_scale=width, col=col)
    for k in range(culms):
        a = rnd.uniform(0, 2 * math.pi)
        out = np.array([math.cos(a), 0.0, math.sin(a) * 0.5])
        lean = culm_lean * rnd.random()
        d = norm(Y * math.cos(lean) + out * math.sin(lean))
        h = rnd.uniform(*culm_h)
        pts, top = arc(out * radius * rnd.random(), d, h, rnd.uniform(0.05, 0.35), 7, toward=out - Y * 0.2)
        tube(m, pts, [culm_r * (1.0 - 0.5 * i / 7) for i in range(8)], "leaf_grass", sides=4, sprite=culm, col=culm_tint)
        ends = [(pts[-1], top)]
        if branchy:
            for i in (3, 4, 5):
                side = norm(rot(top, UP, rnd.choice((-1, 1)) * rnd.uniform(0.4, 0.9)))
                bp, bt = arc(pts[i], side, h * rnd.uniform(0.2, 0.35), 0.2, 3, toward=Y)
                tube(m, bp, [culm_r * 0.7] * 4, "leaf_grass", sides=3, sprite=culm, col=culm_tint)
                ends.append((bp[-1], bt))
        for tip, t in ends:
            for j in range(heads_per_culm):
                hd = norm(t + np.array([rnd.uniform(-0.25, 0.25), 0.0, 0.0]) * (1 + j))
                n = UP - hd * float(np.dot(UP, hd))
                blade(m, rnd.choice(heads), tip - t * 0.02 * j, hd, norm(n), rnd.uniform(*head_len), segs=3, cols=1, droop=0.0, fold=0.0, col=tint)


def lawn_side(m, rnd, width=0.46):
    """A patch of grazed lawn grass from the side: sprigs and short shoots standing shoulder to shoulder."""
    for k in range(34):
        x = rnd.uniform(-0.5, 0.5) * width * 0.88
        z = rnd.uniform(-0.05, 0.05)
        sp = rnd.choice(("sprig_a", "sprig_b", "sprig_c", "sprig_d", "sprig_e", "sprig_c", "sprig_d", "shoot_a", "shoot_b", "shoot_c"))
        size = rnd.uniform(0.06, 0.1) if sp.startswith("sprig") else rnd.uniform(0.09, 0.14)
        d = norm(Y + np.array([rnd.uniform(-0.25, 0.25), 0.0, 0.0]))
        c = pl.leaf_tint(rnd, 1.0, spread=0.12)
        blade(m, sp, np.array([x, -0.004, z]), d, UP, size, segs=2, cols=1, droop=0.0, fold=0.0, col=(c[0], c[1] * 0.97, c[2] * 0.85))
    for k in range(14):  # a few dry blades among the green
        x = rnd.uniform(-0.5, 0.5) * width * 0.85
        d = norm(Y + np.array([rnd.uniform(-0.6, 0.6), 0.0, 0.0]))
        blade(m, rnd.choice(BLADES), np.array([x, 0.0, rnd.uniform(-0.05, 0.05)]), d, UP, rnd.uniform(0.07, 0.13), segs=3, cols=1,
              droop=rnd.uniform(0.2, 0.8) * rnd.choice((-1, 1)), fold=0.0, width_scale=0.55)


def lawn_top(m, rnd):
    """A lawn grass plant from above: sprigs lying out from the middle like a star."""
    for k in range(16):
        a = 2 * math.pi * (k + rnd.uniform(-0.3, 0.3)) / 16
        d = np.array([math.cos(a), math.sin(a), rnd.uniform(0.0, 0.25)])
        start = np.array([0.0, 0.15, 0.0]) + d * rnd.uniform(0.0, 0.03)
        sp = rnd.choice(("sprig_c", "sprig_d", "sprig_e", "shoot_a", "shoot_b", "shoot_c"))
        c = pl.leaf_tint(rnd, 1.0, spread=0.12)
        blade(m, sp, start + UP * 0.002 * k, norm(d), UP, rnd.uniform(0.1, 0.145), segs=2, cols=1, droop=rnd.uniform(0.2, 0.5), fold=0.0,
              col=(c[0], c[1] * 0.97, c[2] * 0.85))


#: name -> (builder(mesh, rnd), seed, card width m, card height m, pixels per metre)
SUBJECTS = {
    "spray_umbrella_a": (lambda m, r: spray_thorn(m, r, pods=5, puffs=0), 11, 0.92, 0.92, 600),
    "spray_umbrella_b": (lambda m, r: spray_thorn(m, r, pods=2, puffs=14), 12, 0.92, 0.92, 600),
    "spray_umbrella_c": (lambda m, r: spray_thorn(m, r, length=0.62, gap=0.022, pods=3), 13, 0.72, 0.72, 660),
    "spray_feather_a": (lambda m, r: spray_thorn(m, r, leaves=("feather_long_a", "feather_long_b"), leaf_len=(0.06, 0.085), per_node=(2, 3),
                                                 gap=0.036, thorn=(0.035, 0.07), thorn_share=0.45, twig="twig_yellow", puffs=60, levels=2),
                        21, 0.9, 0.97, 570),
    "spray_feather_b": (lambda m, r: spray_thorn(m, r, leaves=("feather_long_a", "feather_long_b"), leaf_len=(0.06, 0.085), per_node=(2, 3),
                                                 gap=0.04, thorn=(0.035, 0.07), thorn_share=0.45, twig="twig_grey", levels=2),
                        22, 0.9, 0.97, 570),
    "spray_whistle_a": (lambda m, r: spray_thorn(m, r, leaf_len=(0.03, 0.042), per_node=(1, 3), gap=0.034, length=0.78, thorn=(0.03, 0.06),
                                                 thorn_share=0.9, gall_share=0.3, levels=1, bare=0.35, side_len=(0.3, 0.5)), 31, 0.55, 0.8, 640),
    "spray_whistle_b": (lambda m, r: spray_thorn(m, r, leaf_len=(0.03, 0.042), per_node=(1, 2), gap=0.036, length=0.78, thorn=(0.03, 0.06),
                                                 thorn_share=0.9, gall_share=0.3, levels=1, bare=0.55, side_len=(0.3, 0.5)), 32, 0.55, 0.8, 640),
    "spray_bare_a": (lambda m, r: spray_thorn(m, r, per_node=(1, 1), bare=0.93, thorn_share=0.8, levels=2, twig="twig_grey"), 41, 0.78, 0.9, 560),
    "spray_bare_b": (lambda m, r: spray_thorn(m, r, per_node=(1, 1), bare=0.97, thorn_share=0.5, levels=2, twig="twig_red"), 42, 0.78, 0.9, 560),
    "spray_oval_a": (lambda m, r: spray_leafy(m, r, ("oval_a", "oval_b", "oval_c", "oval_d"), (0.05, 0.075), gap=0.026, tint=(0.62, 0.72, 0.6)),
                     51, 0.66, 0.74, 690),
    "spray_oval_b": (lambda m, r: spray_leafy(m, r, ("oval_a", "oval_b", "oval_c", "oval_d"), (0.05, 0.075), gap=0.03, tint=(0.62, 0.72, 0.6),
                                              turned=0.08, turned_tint=(1.4, 1.1, 0.5)), 52, 0.66, 0.74, 690),
    "spray_fig": (lambda m, r: spray_leafy(m, r, ("oval_b", "oval_c", "oval_d"), (0.11, 0.15), gap=0.045, length=0.5, levels=1,
                                           tint=(0.6, 0.72, 0.55)), 53, 0.78, 0.84, 640),
    "spray_croton_a": (lambda m, r: spray_leafy(m, r, ("narrow_a", "narrow_b", "narrow_c"), (0.07, 0.1), gap=0.03, tint=(1.0, 1.02, 0.95),
                                                turned=0.22, spread=(35, 65)), 61, 0.64, 0.76, 680),
    "spray_croton_b": (lambda m, r: spray_leafy(m, r, ("narrow_a", "narrow_b", "narrow_c"), (0.07, 0.1), gap=0.034, tint=(1.0, 1.02, 0.95),
                                                turned=0.45, spread=(35, 65)), 62, 0.64, 0.76, 680),
    "spray_date_a": (lambda m, r: spray_leafy(m, r, ("small_a", "small_c", "small_d", "small_e"), (0.034, 0.048), gap=0.03, length=0.66, levels=2,
                                              per_node=(2, 3), spine=("thorn_green", (0.035, 0.06)), twig_group="leaf_broad", twig_sprite="twig_green",
                                              tint=(0.9, 0.98, 0.85), spread=(30, 75), kink=0.2, r0=0.0045), 71, 0.68, 0.78, 670),
    "spray_date_b": (lambda m, r: spray_leafy(m, r, ("small_a", "small_c", "small_d", "small_e"), (0.034, 0.048), gap=0.034, length=0.66, levels=2,
                                              per_node=(2, 3), spine=("thorn_green", (0.035, 0.06)), twig_group="leaf_broad", twig_sprite="twig_green",
                                              tint=(0.9, 0.98, 0.85), spread=(30, 75), kink=0.2, r0=0.0045), 72, 0.68, 0.78, 670),
    "spray_sausage": (lambda m, r: spray_feathered(m, r, ("small_c", "small_d", "small_e")), 81, 0.86, 0.86, 620),
    "spray_cork_a": (lambda m, r: spray_spurs(m, r, ("small_a", "small_c", "small_d", "small_e")), 91, 0.58, 0.66, 720),
    "spray_cork_b": (lambda m, r: spray_spurs(m, r, ("small_a", "small_dry_a", "small_dry_b", "small_e"), tint=(1.15, 1.0, 0.7)), 92, 0.58, 0.66, 720),
    # grass, side-on
    "tuft_lawn_a": (lambda m, r: lawn_side(m, r), 101, 0.5, 0.18, 830),
    "tuft_lawn_b": (lambda m, r: lawn_side(m, r), 102, 0.5, 0.18, 830),
    "tuft_lawn_top": (lawn_top, 103, 0.3, 0.3, 980),
    "tuft_red_oat_a": (lambda m, r: tuft(m, r, blades=120, length=(0.28, 0.5), culms=8, culm_h=(0.62, 0.9), heads=("red_oat_a", "red_oat_b"),
                                         head_len=(0.2, 0.26), culm="culm_red", tint=(1.0, 0.9, 0.78)), 111, 0.86, 1.0, 455),
    "tuft_red_oat_b": (lambda m, r: tuft(m, r, blades=130, length=(0.28, 0.52), culms=5, culm_h=(0.55, 0.85), heads=("red_oat_a", "red_oat_b"),
                                         head_len=(0.2, 0.26), culm="culm_red", tint=(1.0, 0.9, 0.78)), 112, 0.86, 1.0, 455),
    "tuft_spear": (lambda m, r: tuft(m, r, blades=100, length=(0.2, 0.38), culms=9, culm_h=(0.4, 0.58), heads=("spear_a", "spear_b"),
                                     head_len=(0.2, 0.25), spread=0.95, culm_lean=0.4), 121, 0.7, 0.74, 510),
    "tuft_wire": (lambda m, r: tuft(m, r, blades=110, length=(0.14, 0.28), culms=11, culm_h=(0.3, 0.46), heads=("bristle",), head_len=(0.06, 0.08),
                                    spread=1.0, culm_lean=0.75, branchy=True, culm_r=0.003, width=0.4, radius=0.09), 131, 0.74, 0.58, 510),
    "tuft_dropseed": (lambda m, r: tuft(m, r, blades=100, length=(0.3, 0.55), culms=8, culm_h=(0.7, 0.95), heads=("cat_tail",),
                                        head_len=(0.26, 0.34), spread=0.6, culm_lean=0.18, droop=(0.2, 0.8)), 141, 0.66, 1.02, 450),
    "tuft_thatch_a": (lambda m, r: tuft(m, r, blades=150, length=(0.6, 1.2), radius=0.16, culms=9, culm_h=(1.5, 2.15), heads=("thatch_a", "thatch_b"),
                                        head_len=(0.48, 0.6), culm="culm_red", spread=0.6, culm_lean=0.16, droop=(0.5, 1.5), width=0.55,
                                        tint=(1.0, 0.93, 0.84), culm_r=0.004), 151, 1.2, 2.3, 345),
    "tuft_thatch_b": (lambda m, r: tuft(m, r, blades=160, length=(0.6, 1.25), radius=0.16, culms=6, culm_h=(1.4, 2.1), heads=("thatch_a", "thatch_b"),
                                        head_len=(0.48, 0.6), culm="culm_red", spread=0.6, culm_lean=0.16, droop=(0.5, 1.5), width=0.55,
                                        tint=(1.0, 0.93, 0.84), culm_r=0.004), 152, 1.2, 2.3, 345),
    # the tall grasses ("tall" atlas): head-high and over
    "tuft_elephant_a": (lambda m, r: tuft(m, r, blades=170, length=(1.0, 1.9), radius=0.22, culms=7, culm_h=(2.4, 3.2), heads=("cat_tail",),
                                          head_len=(0.2, 0.28), spread=0.55, culm_lean=0.14, droop=(0.6, 1.6), width=0.72,
                                          tint=(0.6, 0.92, 0.42), culm_r=0.006), 161, 2.0, 3.3, 290),
    "tuft_elephant_b": (lambda m, r: tuft(m, r, blades=180, length=(1.0, 2.0), radius=0.22, culms=5, culm_h=(2.3, 3.1), heads=("cat_tail",),
                                          head_len=(0.2, 0.28), spread=0.55, culm_lean=0.14, droop=(0.6, 1.6), width=0.72,
                                          tint=(0.66, 0.9, 0.44), culm_r=0.006), 162, 2.0, 3.3, 290),
    "tuft_guinea_a": (lambda m, r: tuft(m, r, blades=150, length=(0.6, 1.1), radius=0.15, culms=8, culm_h=(1.3, 1.9),
                                        heads=("thatch_a", "thatch_b"), head_len=(0.3, 0.4), spread=0.7, culm_lean=0.2,
                                        droop=(0.5, 1.4), width=0.62, tint=(0.74, 0.95, 0.5), culm_r=0.0035), 171, 1.4, 2.0, 320),
    "tuft_guinea_b": (lambda m, r: tuft(m, r, blades=160, length=(0.6, 1.15), radius=0.15, culms=6, culm_h=(1.25, 1.85),
                                        heads=("thatch_a", "thatch_b"), head_len=(0.3, 0.4), spread=0.7, culm_lean=0.2,
                                        droop=(0.5, 1.4), width=0.62, tint=(0.8, 0.94, 0.52), culm_r=0.0035), 172, 1.4, 2.0, 320),
    "tuft_yellow_thatch_a": (lambda m, r: tuft(m, r, blades=130, length=(0.7, 1.3), radius=0.16, culms=12, culm_h=(2.0, 2.9),
                                               heads=("thatch_a", "thatch_b"), head_len=(0.36, 0.5), spread=0.55, culm_lean=0.12,
                                               droop=(0.4, 1.3), width=0.5, tint=(1.06, 0.96, 0.72), culm_r=0.004), 181, 1.3, 3.0, 300),
    "tuft_yellow_thatch_b": (lambda m, r: tuft(m, r, blades=140, length=(0.7, 1.35), radius=0.16, culms=9, culm_h=(1.9, 2.8),
                                               heads=("thatch_a", "thatch_b"), head_len=(0.36, 0.5), spread=0.55, culm_lean=0.12,
                                               droop=(0.4, 1.3), width=0.5, tint=(1.06, 0.96, 0.72), culm_r=0.004), 182, 1.3, 3.0, 300),
    "tuft_bristle_a": (lambda m, r: tuft(m, r, blades=120, length=(0.45, 0.8), radius=0.12, culms=10, culm_h=(1.1, 1.6), heads=("bristle",),
                                         head_len=(0.2, 0.28), spread=0.65, culm_lean=0.2, droop=(0.4, 1.2), width=0.5,
                                         tint=(1.02, 0.97, 0.72), culm_r=0.003), 191, 1.0, 1.7, 380),
    "tuft_bristle_b": (lambda m, r: tuft(m, r, blades=130, length=(0.45, 0.85), radius=0.12, culms=7, culm_h=(1.05, 1.55), heads=("bristle",),
                                         head_len=(0.2, 0.28), spread=0.65, culm_lean=0.2, droop=(0.4, 1.2), width=0.5,
                                         tint=(1.02, 0.97, 0.72), culm_r=0.003), 192, 1.0, 1.7, 380),
    # the forest's grasses ("forest" atlas): the jungle's floor, green the year round and broad in the blade
    "tuft_basket_a": (lambda m, r: tuft(m, r, blades=90, length=(0.06, 0.13), radius=0.2, spread=1.25, droop=(0.2, 0.9), width=1.25,
                                        culms=5, culm_h=(0.14, 0.22), heads=("bristle",), head_len=(0.05, 0.07), culm_lean=0.5,
                                        tint=(0.5, 0.92, 0.36), culm_tint=GREEN_STEM, culm_r=0.0015), 201, 0.5, 0.24, 800),
    "tuft_basket_b": (lambda m, r: tuft(m, r, blades=100, length=(0.06, 0.14), radius=0.2, spread=1.25, droop=(0.2, 0.9), width=1.25,
                                        culms=2, culm_h=(0.14, 0.2), heads=("bristle",), head_len=(0.05, 0.07), culm_lean=0.5,
                                        tint=(0.56, 0.92, 0.38), culm_tint=GREEN_STEM, culm_r=0.0015), 202, 0.5, 0.24, 800),
    "tuft_sedge_a": (lambda m, r: tuft(m, r, blades=110, length=(0.3, 0.62), radius=0.07, spread=1.05, droop=(0.8, 1.9), width=0.62,
                                       tint=(0.4, 0.8, 0.32)), 211, 0.9, 0.6, 560),
    "tuft_sedge_b": (lambda m, r: tuft(m, r, blades=120, length=(0.3, 0.66), radius=0.07, spread=1.05, droop=(0.8, 1.9), width=0.62,
                                       culms=4, culm_h=(0.5, 0.68), heads=("bristle",), head_len=(0.07, 0.1), culm_lean=0.3,
                                       tint=(0.44, 0.82, 0.32), culm_tint=GREEN_STEM), 212, 0.9, 0.7, 560),
    "tuft_forest_a": (lambda m, r: tuft(m, r, blades=110, length=(0.22, 0.42), radius=0.1, spread=1.0, droop=(0.3, 1.1), width=2.0,
                                        culms=6, culm_h=(0.6, 0.92), heads=("cat_tail",), head_len=(0.12, 0.18), culm_lean=0.35,
                                        tint=(0.5, 0.9, 0.36), culm_tint=GREEN_STEM, culm_r=0.003), 221, 0.8, 0.95, 520),
    "tuft_forest_b": (lambda m, r: tuft(m, r, blades=120, length=(0.22, 0.45), radius=0.1, spread=1.0, droop=(0.3, 1.1), width=2.0,
                                        culms=3, culm_h=(0.55, 0.85), heads=("cat_tail",), head_len=(0.12, 0.18), culm_lean=0.35,
                                        tint=(0.55, 0.9, 0.38), culm_tint=GREEN_STEM, culm_r=0.003), 222, 0.8, 0.9, 520),
    "tuft_palm_grass_a": (lambda m, r: tuft(m, r, blades=120, length=(0.7, 1.3), radius=0.14, spread=0.8, droop=(0.6, 1.5), width=1.9,
                                            culms=5, culm_h=(1.3, 1.85), heads=("cat_tail",), head_len=(0.3, 0.42), culm_lean=0.2,
                                            tint=(0.46, 0.88, 0.34), culm_tint=GREEN_STEM, culm_r=0.004), 231, 1.8, 1.9, 420),
    "tuft_palm_grass_b": (lambda m, r: tuft(m, r, blades=130, length=(0.7, 1.35), radius=0.14, spread=0.8, droop=(0.6, 1.5), width=1.9,
                                            culms=3, culm_h=(1.2, 1.75), heads=("cat_tail",), head_len=(0.3, 0.42), culm_lean=0.2,
                                            tint=(0.52, 0.88, 0.36), culm_tint=GREEN_STEM, culm_r=0.004), 232, 1.8, 1.8, 420),
}



def fitted(subjects, pixels=640, margin=0.015, tall=960):
    """``subjects`` with each card sized to what its builder makes: as wide as twice the furthest reach
    to either side (the stem stays in the middle of the bottom edge) and as tall as the top, at the
    resolution that makes its longer side ``pixels`` (``tall`` for the tall grasses, which fill more of the
    screen; the written size is only a first guess)."""
    import random
    out = {}
    for name, (fn, seed, _w, _h, _ppm) in subjects.items():
        m = pl.Mesh()
        fn(m, random.Random(seed))
        lo, hi = m.bounds()
        w = 2.0 * max(abs(float(lo[0])), abs(float(hi[0]))) + 2 * margin
        h = float(hi[1]) + margin
        tall_grass = name.startswith(("tuft_elephant", "tuft_guinea", "tuft_yellow_thatch", "tuft_bristle", "tuft_palm_grass"))
        out[name] = (fn, seed, w, h, (tall if tall_grass else pixels) / max(w, h))
    return out


if __name__ == "__main__":
    bake.SUBJECTS = fitted(SUBJECTS)
    bake.main()
