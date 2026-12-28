#!/usr/bin/env python3
"""Sandbag laying plans: where every bag of a wall goes, course by course (no bpy).

A plan is a list of :class:`Bag` records. The blockout draws each as a box; the detail stage
(bags.py) builds a filled pillow at the same place. ART_DIRECTION.md 3.1 and 4 give the rules:
courses of COURSE_HEIGHT in running bond, walls two bags thick alternate a course of two rows of
stretchers (bags along the wall) with a course of headers (bags across it), each course steps in
BATTER on the outer face, bags vary in length, fill and yaw, and a course wanders along its wall.

    import sandbags as sb
    bags = sb.wall((-1.8, -1.35), (1.8, -1.35), thickness=0.6, courses=9, outer=-1, seed=1)
    bags += sb.ring(rect, ...)   # a closed rectangle of walls with interlocking corners

Coordinates: metres, Z up; ``z`` of a bag is the bottom of its course.
"""
from __future__ import annotations

import math
import random
from dataclasses import dataclass
from typing import List, Optional, Sequence, Tuple

import blueprint as M

Vec2 = Tuple[float, float]


@dataclass
class Bag:
    """One filled bag as laid. ``yaw_deg``: direction of its long axis (atan2 of y, x)."""
    x: float
    y: float
    z: float                    # bottom of its course
    yaw_deg: float
    length: float
    width: float
    height: float
    course: int
    wall: str
    seed: int
    kind: str = "hessian"       # "hessian" or "poly" (woven polypropylene)
    outer: Tuple[float, float] = (0.0, 0.0)     # unit plan normal of the wall's outer face (0, 0 inside)
    top: bool = False           # in the top course of its wall
    split: bool = False         # split along the seam, earth spilled (old bottom courses)


def _rng(*key) -> random.Random:
    """A generator seeded by its key (strings seed deterministically, unlike hash())."""
    return random.Random("bags|" + "|".join(map(str, key)))


def _wander(t: float, seed: int, amp: float) -> float:
    """Smooth lateral wander of a course along its wall (m), t in metres along the wall."""
    r = _rng("wander", seed)
    a1, a2 = r.uniform(0, 2 * math.pi), r.uniform(0, 2 * math.pi)
    return amp * (0.7 * math.sin(t / 1.3 + a1) + 0.3 * math.sin(t / 0.55 + a2))


def course(a: Vec2, b: Vec2, thickness: float, z: float, kind: str, outer: int, k: int, wall_name: str, seed: int,
           shift: float = 0.0, top: bool = False, split_share: float = 0.0, poly_share: float = 1.0 / 6.0,
           sag: float = 0.0) -> List[Bag]:
    """One course of a straight wall whose centre line runs from ``a`` to ``b``.

    kind      "stretchers2" (two rows of bags along the wall), "headers" (bags across it) or
              "stretchers" (one row along the wall: single-bag walls, parapets, roof edges)
    outer     +1 if the outer face is on the left of a->b, -1 on the right, 0 for no batter
    shift     running-bond offset of the first joint (m); alternate courses pass half a bag
    sag       how far (m) the course sinks at mid-wall (top courses)
    """
    ax, ay = a
    bx, by = b
    length = math.hypot(bx - ax, by - ay)
    if length < 0.15:
        return []
    ux, uy = (bx - ax) / length, (by - ay) / length
    nx, ny = -uy, ux                                    # left normal
    yaw_along = math.degrees(math.atan2(uy, ux))
    out_n = (nx * outer, ny * outer) if outer else (0.0, 0.0)
    r = _rng("course", wall_name, k, seed)
    bags: List[Bag] = []
    # batter: the outer face steps in, the inner face stays
    t_eff = thickness - (k * M.BATTER if outer else 0.0)
    off_c = -outer * (k * M.BATTER) / 2.0 if outer else 0.0    # centre moves away from the outer side

    def add(s_mid, lateral, yaw, l, w):
        wob = _wander(s_mid, seed + 31 * k, 0.018)
        px = ax + ux * s_mid + nx * (lateral + off_c + wob)
        py = ay + uy * s_mid + ny * (lateral + off_c + wob)
        mid = 1.0 - (2.0 * s_mid / length - 1.0) ** 2
        rr = _rng("bag", wall_name, k, round(s_mid, 3), round(lateral, 3), seed)
        jl, jt = rr.uniform(-0.018, 0.018), rr.uniform(-0.012, 0.012)            # laid by hand
        px += ux * jl + nx * jt
        py += uy * jl + ny * jt
        bags.append(Bag(px, py, z - sag * mid + rr.uniform(-0.004, 0.004), yaw + rr.uniform(-5.0, 5.0),
                        l * rr.uniform(0.94, 1.06), w * rr.uniform(0.94, 1.04), M.BAG_HEIGHT * rr.uniform(0.9, 1.08),
                        k, wall_name, rr.randrange(1 << 30),
                        "poly" if rr.random() < poly_share else "hessian",
                        out_n, top, rr.random() < split_share))

    if kind in ("stretchers", "stretchers2"):
        rows = [0.0] if kind == "stretchers" else [-(t_eff / 4.0), (t_eff / 4.0)]
        w = min(M.BAG_WIDTH, t_eff / len(rows))
        n = max(1, round(length / M.BAG_LENGTH))
        pitch = length / n
        for ri, lat in enumerate(rows):
            sh = (shift + (0.5 * pitch if ri == 1 and kind == "stretchers2" else 0.0)) % pitch
            starts = [sh + i * pitch for i in range(-1, n + 1)]
            for s0 in starts:
                lo, hi = max(0.0, s0), min(length, s0 + pitch)
                if hi - lo < 0.12:
                    continue
                add((lo + hi) / 2.0, lat, yaw_along, hi - lo - 0.012, w)
    elif kind == "headers":
        n = max(1, round(length / M.BAG_WIDTH))
        pitch = length / n
        for i in range(n):
            add((i + 0.5) * pitch, 0.0, yaw_along + 90.0, t_eff - 0.02, pitch - 0.01)
    else:
        raise ValueError("unknown course kind %r" % kind)
    # polypropylene share: one in six, never two neighbours in a row (re-roll on the record)
    for i in range(1, len(bags)):
        if bags[i].kind == "poly" and bags[i - 1].kind == "poly":
            bags[i].kind = "hessian"
    return bags


def wall(a: Vec2, b: Vec2, thickness: float, courses: int, outer: int, seed: int, name: str = "wall",
         z0: float = 0.0, double: bool = True, split_bottom: int = 0, top_sag: float = 0.0) -> List[Bag]:
    """A straight free-standing wall: ``courses`` courses from ``z0``.

    ``double`` alternates two-row stretcher courses with header courses (walls two bags thick);
    otherwise every course is one row of stretchers in running bond. ``split_bottom``: that many
    bottom courses are old (a share of their bags split, ART 3.1).
    """
    bags: List[Bag] = []
    for k in range(courses):
        if double:
            kind = "stretchers2" if k % 2 == 0 else "headers"
        else:
            kind = "stretchers"
        top = k == courses - 1
        bags += course(a, b, thickness, z0 + k * M.COURSE_HEIGHT, kind, outer, k, name, seed,
                       shift=(M.BAG_LENGTH / 2.0) * ((k // (2 if double else 1)) % 2), top=top,
                       split_share=(1.0 / 12.0 if k < split_bottom else 0.0), sag=top_sag if top else 0.0)
    return bags


def ring(x0: float, x1: float, y0: float, y1: float, thickness: float, courses: int, seed: int,
         gaps: Sequence[Tuple[str, float, float]] = (), z0: float = 0.0, split_bottom: int = 0,
         top_sag: float = 0.0, name: str = "ring") -> List[Bag]:
    """A closed rectangle of walls two bags thick (outer faces at x0, x1, y0, y1) with interlocking
    corners: even courses run the front and back walls through the corners, odd courses the sides.

    gaps   ("front" | "back" | "left" | "right", lo, hi): openings along that wall (world x for
           front/back, world y for left/right), through every course.
    """
    t = thickness
    bags: List[Bag] = []
    for k in range(courses):
        z = z0 + k * M.COURSE_HEIGHT
        kind = "stretchers2" if k % 2 == 0 else "headers"
        through_fb = k % 2 == 0
        top = k == courses - 1
        sag = top_sag if top else 0.0
        split = 1.0 / 12.0 if k < split_bottom else 0.0
        shift = (M.BAG_LENGTH / 2.0) * ((k // 2) % 2)
        walls = {
            # name: (a, b on the centre line, increasing along the axis; outer side; axis)
            "front": ((x0, y0 + t / 2), (x1, y0 + t / 2), -1, 0),
            "back": ((x0, y1 - t / 2), (x1, y1 - t / 2), +1, 0),
            "left": ((x0 + t / 2, y0), (x0 + t / 2, y1), +1, 1),
            "right": ((x1 - t / 2, y0), (x1 - t / 2, y1), -1, 1),
        }
        for wname, (a, b, outer, i) in walls.items():
            lo, hi = a[i], b[i]
            if (wname in ("front", "back")) != through_fb:      # butts between the others in this course
                lo, hi = lo + t, hi - t
            pieces = [(lo, hi)]
            for gw, glo, ghi in gaps:
                if gw == wname:
                    pieces = [seg for p, q in pieces for seg in ((p, min(q, glo)), (max(p, ghi), q)) if seg[1] - seg[0] > 0.12]
            for pi, (p, q) in enumerate(pieces):
                pa, pb = list(a), list(b)
                pa[i], pb[i] = p, q
                bags += course(tuple(pa), tuple(pb), t, z, kind, outer, k, "%s_%s%d" % (name, wname, pi), seed,
                               shift=shift, top=top, split_share=split, sag=sag)
    return bags


def stats(bags: List[Bag]) -> str:
    """One line: how many bags, how many polypropylene, how many split."""
    n = len(bags)
    poly = sum(1 for b in bags if b.kind == "poly")
    split = sum(1 for b in bags if b.split)
    return "%d bags (%d polypropylene, %d split)" % (n, poly, split)


if __name__ == "__main__":
    g = M.GP
    plan = ring(-g.out_x, g.out_x, -g.out_y, g.out_y, g.wall_t, g.courses, seed=7,
                gaps=[("back", g.entrance_x[0], g.entrance_x[1])], split_bottom=3, top_sag=0.04, name="gp")
    print("guard post walls:", stats(plan))
