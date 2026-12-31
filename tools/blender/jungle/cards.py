"""Leaf cards cut to the outline of their leaf (numpy only).

A leaf drawn on a rectangle is mostly empty: every empty pixel is still rasterised, sampled and alpha-tested, in
the picture, in each shadow map and by every ray. ``plants.blade`` and ``plants.palmate`` ask here for the
smallest shape with the vertices they have anyway, which costs no triangles and shows the same leaf. It also
lets ``pack.py`` lay leaves closer together, since only what is inside a card is ever seen.

All coordinates are fractions of the sprite: across from its left, up from its stalk end. A sprite's record holds

    profile  [left, right]: how far the leaf reaches at PROFILE equal steps up it (None where there is none)
    hull     the corners of its convex hull, anticlockwise

both with a margin round the leaf already in them (``pack.MARGIN``).
"""
import itertools
import math
import random

import numpy as np

#: steps up a sprite at which its outline is measured
PROFILE = 64

_cache = {}
#: sprite -> set of the polygons cards have asked for (what ``pack.py`` has to keep clear of other leaves)
used = {}


def _edge(limits, knots):
    """The left edge of a card: at each knot, as far in as the straight lines between knots can go without
    crossing ``limits`` (one per profile step, None = no leaf there)."""
    knots = np.asarray(knots, dtype=np.float64)
    count = len(knots)
    ts, most = [], []
    for i, limit in enumerate(limits):
        if limit is not None:       # a step holds its leaf from its lower to its upper end
            ts += [i / len(limits), (i + 1) / len(limits)]
            most += [limit, limit]
    ts, most = np.array(ts), np.array(most)
    seg = np.clip(np.searchsorted(knots, ts, side="right") - 1, 0, count - 2)
    f = np.clip((ts - knots[seg]) / (knots[seg + 1] - knots[seg]), 0.0, 1.0)
    pull = np.zeros((len(ts), count))       # how much each knot decides the line at each t
    pull[np.arange(len(ts)), seg] = 1.0 - f
    pull[np.arange(len(ts)), seg + 1] += f
    worth = np.zeros(count)
    worth[:-1] += np.diff(knots) * 0.5
    worth[1:] += np.diff(knots) * 0.5
    rng = random.Random(1)
    best, best_area = np.zeros(count), -1.0
    for attempt in range(24):
        y = np.zeros(count)
        for turn in range(12):
            order = list(range(count))
            rng.shuffle(order)
            step = 1.0 if turn > 5 or attempt == 0 else rng.uniform(0.2, 1.0)
            for k in order:
                on = pull[:, k] > 1e-6
                room = 0.5
                if on.any():
                    rest = pull[on] @ y - pull[on, k] * y[k]
                    room = min(0.5, float(((most[on] - rest) / pull[on, k]).min()))
                y[k] = max(0.0, y[k] + (room - y[k]) * step)
        area = float(worth @ y)
        if area > best_area + 1e-12 and (pull @ y <= most + 1e-9).all():
            best, best_area = y, area
    return [float(v) for v in best]


def outline(sprite, rec, knots):
    """(left, right) edges of the card of ``sprite`` with rows at ``knots``: one fraction per knot each."""
    key = (sprite, tuple(round(k, 5) for k in knots))
    if key not in _cache:
        left = _edge(rec["profile"][0], knots)
        right = [1.0 - v for v in _edge([None if r is None else 1.0 - r for r in rec["profile"][1]], knots)]
        _cache[key] = (left, right)
        used.setdefault(sprite, set()).add(tuple(zip(left, knots)) + tuple(zip(right, knots))[::-1])
    return _cache[key]


def best_knots(sprite, rec, segs):
    """Where ``segs`` quads up a card had better meet for the smallest card: ``segs + 1`` heights from 0 to 1."""
    key = (sprite, segs)
    if key not in _cache:
        best = None
        for inner in itertools.combinations([k / 10 for k in range(1, 10)], segs - 1):
            knots = (0.0, *inner, 1.0)
            left = _edge(rec["profile"][0], knots)
            right = _edge([None if r is None else 1.0 - r for r in rec["profile"][1]], knots)
            wide = 1.0 - np.array(left) - np.array(right)
            area = float(((wide[1:] + wide[:-1]) * 0.5 * np.diff(knots)).sum())
            if best is None or area < best[0] - 1e-9:
                best = (area, knots)
        _cache[key] = best[1]
    return _cache[key]


def convex_hull(points):
    """The convex hull of (x, y) points, anticlockwise."""
    pts = sorted(set(map(tuple, points)))

    def half(ps):
        out = []
        for p in ps:
            while len(out) > 1 and _cross(out[-2], out[-1], p) <= 0:
                out.pop()
            out.append(p)
        return out[:-1]
    return half(pts) + half(pts[::-1])


def _cross(o, a, b):
    return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])


def polygon(sprite, rec, corners):
    """A convex polygon of ``corners`` corners (or fewer) round the whole leaf, anticlockwise.

    Starts from the hull and drops, one at a time, the side whose loss adds the least area (its neighbours are
    drawn out until they meet), so corners can lie a little outside the sprite.
    """
    key = (sprite, "polygon", corners)
    if key not in _cache:
        asp = rec["aspect"]
        poly = [(x * asp, y) for x, y in rec["hull"]]
        while len(poly) > corners:
            best = None
            n = len(poly)
            for i in range(n):      # drop the side from i to i + 1
                a, b, c, d = poly[i - 1], poly[i], poly[(i + 1) % n], poly[(i + 2) % n]
                r, s = (b[0] - a[0], b[1] - a[1]), (c[0] - d[0], c[1] - d[1])
                det = r[0] * s[1] - r[1] * s[0]
                if abs(det) < 1e-12:
                    continue
                t = ((c[0] - b[0]) * s[1] - (c[1] - b[1]) * s[0]) / det
                u = ((c[0] - b[0]) * r[1] - (c[1] - b[1]) * r[0]) / det
                if t < 0 or u < 0:
                    continue        # they part instead of meeting
                p = (b[0] + r[0] * t, b[1] + r[1] * t)
                area = abs(_cross(b, c, p))
                if best is None or area < best[0]:
                    best = (area, i, p)
            if best is None:
                break
            _, i, p = best
            j = (i + 1) % n
            poly[i] = p
            poly.pop(j)
        _cache[key] = [(x / asp, y) for x, y in poly]
        used.setdefault(sprite, set()).add(tuple(_cache[key]))
    return _cache[key]


def rim(points, sides=16):
    """A hull of about ``sides`` corners: ``points``' support lines in that many directions, met with each other."""
    p = np.asarray(points, dtype=np.float64)
    lines = []
    for k in range(sides):
        a = 2 * math.pi * k / sides
        d = np.array([math.cos(a), math.sin(a)])
        lines.append((d, float((p @ d).max())))
    out = []
    for (d0, r0), (d1, r1) in zip(lines, lines[1:] + lines[:1]):
        out.append(tuple(np.linalg.solve(np.array([d0, d1]), np.array([r0, r1]))))
    return convex_hull([(float(x), float(y)) for x, y in out])
