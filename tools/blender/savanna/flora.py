#!/usr/bin/env python3
"""The savanna's trees, shrubs and low plants as game meshes (see ``../jungle/plants.py`` for the builders).

    import flora, plants
    plants.build_mesh("umbrella_thorn", seed=1, lod=0)

Importing this module registers the savanna species in ``plants.SPECIES`` in place of the jungle's, and
adds the savanna's barks and layers. docs/21-savanna-foliage.md has the plant list and why each is in it.
"""
import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import atlas  # noqa: E402,F401  (points the jungle tools at the savanna set)
import plants as pl  # noqa: E402
from plants import UP, arc, blade, heading, norm, rot, side_of, species, tube  # noqa: E402,F401

pl.SPECIES.clear()

#: bark group -> (Poly Haven set, tint)
pl.BARKS.update({
    "bark_thorn": ("bark_brown_01", (0.6, 0.58, 0.56)),        # dark, furrowed: the big thorn trees
    "bark_fever": ("fever_tree_bark", (1.0, 1.0, 1.0)),        # the fever tree's own
    "bark_plated": ("bark_brown_02", (0.85, 0.82, 0.78)),      # desert date, sausage tree, small thorn trees
    "bark_pale": ("bark_willow_02", (1.0, 0.98, 0.92)),        # corkwood, fig, shrub stems
    "bark_camp": ("bark_willow_02", (0.62, 0.5, 0.4)),         # the camp thorn: deep, stringy furrows, brown
    "bark_twig": ("bark_brown_02", (0.7, 0.65, 0.6)),          # twigs inside the baked sprays
    "soil_mound": ("red_laterite_soil_stones", (0.74, 0.6, 0.48)),
})
pl.LEAF_ATLAS["camp"] = "thorn"      # the camp thorn's leaves: the thorn trees', letting more light through
pl.TRANSLUCENCY.update({"camp": 0.55, "thicket": 0.35, "thorn": 0.4, "broad": 0.35, "grass": 0.5, "tall": 0.5, "forest": 0.5})
pl.TRANSMIT_GAIN.update({"camp": 2.4, "thicket": 1.8, "thorn": 2.0, "broad": 1.8, "grass": 1.6, "tall": 1.6, "forest": 1.6})
pl.TREE_LAYERS |= {"large tree", "small tree"}
pl.WIND_REF.update({"large tree": 3.0, "small tree": 2.0, "shrub": 1.0, "low": 1.0})
pl.BARKS.update({
    "bark_fig": ("bark_willow_02", (1.0, 0.93, 0.74)),         # the sycamore fig's yellowish bark
    "bark_dead": ("bark_willow_02", (0.95, 0.93, 0.9)),        # sun-bleached dead wood
    "leafage": ("bark_brown_02", (0.25, 0.32, 0.14)),          # a thicket's heart (in the game: export.write_leafage's own texture)
})

from plants import crown_cards, crown_field, from_yup, leaf_tint, wood  # noqa: E402

TAU = 2 * math.pi


def _tg():
    return pl._tg()


def _tinted(c, tint):
    return (c[0] * tint[0], c[1] * tint[1], c[2] * tint[2])


# ------------------------------------------------------------------------------------------------- trees


def pad_cards(m, sk, rnd, sprays, reach, size, per_node, centre, radii, hang=0.12, skip=0.0, tint=(1.0, 1.0, 1.0), tilt=(-0.1, 0.18)):
    """Leaf pads on the outer twigs of a skeleton, lying nearly level: the layered crown of a thorn tree.

    Each card is a whole spray seen from above. Level cards in two or three layers are what make the
    flat top; from below there is sky between the leaves. Returns the number of cards.
    """
    tg = _tg()
    tipd = tg.tip_distance(sk)
    count = 0
    for i in range(len(sk.pos)):
        if tipd[i] > reach or sk.parent[i] < 0 or sk.tag[i] == "trunk" or rnd.random() < skip:
            continue
        p = from_yup(sk.pos[i])
        rel = (p - centre) / radii
        out = np.array([rel[0], rel[1], 0.0])
        out = norm(out) if np.linalg.norm(out) > 0.08 else heading(rnd.uniform(0, TAU))
        light = min(1.0, max(0.0, 0.5 + 0.5 * rel[2]))      # the underside of the crown is in its own shade
        for _ in range(rnd.randint(*per_node)):
            d = norm(rot(out, UP, rnd.uniform(-1.2, 1.2)) + UP * rnd.uniform(*tilt))
            length = rnd.uniform(*size)
            col = _tinted(leaf_tint(rnd, 0.35 + 0.65 * light, spread=0.1), tint)
            blade(m, rnd.choice(sprays), p - d * length * 0.22, d, UP, length, segs=2, cols=1, droop=hang * rnd.uniform(0.3, 1.3),
                  fold=rnd.uniform(-0.06, 0.1), twist=rnd.uniform(-0.25, 0.25), col=col)
            count += 1
    return count


def _tree(m, rnd, trunk_h, trunk_r, top, crown_r, sprays, card, bark="bark_thorn", tile=0.8, leaders=(3, 4), lead_out=(0.45, 0.8),
          lens=(0.8, 1.2), ball=None, attractors=1400, step=0.34, per_node=(1, 2), reach=0.9, flat=True, hang=0.12, skip=0.0,
          min_radius=0.04, lean=0.12, sag=0.006, tint=(1.0, 1.0, 1.0), flare=0.3, tip_r=0.012, stems=1, browse=0.0, power=0.25,
          card_bark=None, influence=6.0, sides=0.7):
    """A savanna tree: a short trunk that splits into a few leaning leaders, and a crown grown from them.

    top: the crown's top, metres. lens: (above, below) the crown's widest level for a flat-topped crown;
    ball: (radius, half height) for a round one instead. flat: lay the spray cards level (thorn trees) or
    hang them outwards (broad-leaved trees). stems: more than one makes it fork at the ground.
    browse: nothing grows below this height (animals eat what they reach). Returns the skeleton.
    """
    tg = _tg()
    sk = tg.Skeleton()
    root = sk.add((0, 0, 0), -1, "trunk", radius=trunk_r * 1.2, fixed=True)
    lean_v = np.array([rnd.uniform(-lean, lean), 1.0, rnd.uniform(-lean, lean)])
    trunk = sk.chain((0, 0, 0), lean_v, trunk_h, 0.35, root, rnd, wobble=0.05, tag="trunk")
    if ball:
        centre_y = np.array([0.0, top - ball[1], 0.0])
        under = centre_y[1] - ball[1] * 0.5
    else:
        centre_y = np.array([0.0, top - lens[0], 0.0])
        under = centre_y[1] - lens[1] * 0.6
    n = rnd.randint(*leaders)
    az0 = rnd.uniform(0, TAU)
    sources = []
    for k in range(n):
        az = az0 + TAU * k / n + rnd.uniform(-0.4, 0.4)
        out = rnd.uniform(*lead_out)
        d = np.array([math.cos(az) * out, 1.0, math.sin(az) * out])
        start = trunk[-1] if stems == 1 or k == 0 else trunk[min(len(trunk) - 1, 1)]
        length = max(0.6, (under - sk.pos[start][1]) / norm(d)[1] * rnd.uniform(0.85, 1.05))
        leader = sk.chain(sk.pos[start], d, length, 0.4, start, rnd, wobble=0.12, tag="limb")
        sources += leader[len(leader) // 2:]
    if ball:
        att = tg.sample_ellipsoid(rnd, attractors, centre_y, np.array([ball[0], ball[1], ball[0]]), shell=0.35)
    else:
        att = tg.sample_lens(rnd, attractors, centre_y, crown_r, top=lens[0], bottom=lens[1], power=power)
    att = [a for a in att if a[1] >= browse]
    tg.space_colonize(sk, sources, att, step=step, influence=step * influence, kill=step * 1.7, tropism=(0, 0.05, 0), rnd=rnd, jitter=0.15)
    tg.pipe_radii(sk, tip_r, 2.4, root_radius=trunk_r)
    tg.smooth(sk, 2, 0.5)
    tg.sag(sk, sag)

    def flare_fn(y, a):
        return 1.0 + flare * max(0.0, 1.0 - y / 0.9) ** 2

    m.field = crown_field(top, trunk_r, crown_r)
    wood(m, sk, bark, tile, min_radius=max(min_radius, (0.045, 0.07, 0.14)[m.lod] * trunk_r / 0.3), side_scale=sides, flare=flare_fn)
    m.trunk = (trunk_r * (1.0 + 0.5 * flare), bark, tile)
    centre = from_yup(centre_y)
    if ball:
        radii = np.array([ball[0], ball[0], ball[1] * 1.2])
    else:
        radii = np.array([crown_r, crown_r, max(lens) * 1.2])
    if sprays:
        if flat:
            pad_cards(m, sk, rnd, sprays, reach, card, per_node, centre, radii, hang=hang, skip=skip, tint=tint)
        else:
            crown_cards(m, sk, rnd, sprays, reach, card, per_node, centre, radii, group=card_bark, hang=hang, skip=skip)
    m.field = None
    return sk


@species("umbrella_thorn", "Vachellia tortilis", "large tree",
         "The umbrella thorn, the outline of the savanna: a short dark trunk, a few leaning limbs, and a flat "
         "crown wider than the tree is tall, in level layers of tiny leaves with the sky showing through.", seeds=(1, 2))
def umbrella_thorn(m, rnd):
    top = rnd.uniform(6.5, 8.5)
    _tree(m, rnd, trunk_h=rnd.uniform(2.0, 2.9), trunk_r=rnd.uniform(0.22, 0.3), top=top, crown_r=rnd.uniform(5.0, 6.6),
          sprays=("spray_umbrella_a", "spray_umbrella_b", "spray_umbrella_c"), card=(1.5, 2.1), lens=(0.7, 1.1), attractors=1500,
          lead_out=(0.55, 0.95), browse=top - 2.2)


def spline(points, step):
    """Points about ``step`` metres apart on a smooth curve through ``points`` (rows of any width: a radius can ride along)."""
    p = np.asarray(points, dtype=np.float64)
    p = np.concatenate([[2 * p[0] - p[1]], p, [2 * p[-1] - p[-2]]])
    out = []
    for a, b, c, d in zip(p, p[1:], p[2:], p[3:]):
        n = max(1, int(round(np.linalg.norm((c - b)[:3]) / step)))
        for t in np.arange(n) / n:
            out.append(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t ** 3))
    return np.array(out + [p[-2]])


def gnarled_wood(m, sk, bark, tile, rnd, min_radius, flutes=0.26, flare=0.6):
    """The bark of a skeleton like :func:`plants.wood`, for a tree seen from close by: thick wood is not round but runs in
    ridges and hollows that wind along it, swells where a branch leaves it, and spreads into roots at the ground.

    flutes: the depth of the hollows, as a share of the radius. flare: how much wider the foot is.
    """
    tg = _tg()
    joints = {}
    for i, kids in enumerate(sk.children):
        if len(kids) > 1:
            joints[i] = max(sorted(sk.radius[k] for k in kids)[:-1])       # the thickest that leaves
    for chain in tg.chains(sk):
        phases = [rnd.uniform(0, TAU) for _ in range(5)]                    # (drawn for every chain: the same at every level)
        if len(chain) < 2 or sk.radius[chain[1]] < min_radius:
            continue
        pts = np.array([sk.pos[i] for i in chain])
        rad = np.array([sk.radius[i] for i in chain])
        foot = sk.parent[chain[0]] < 0
        if not foot:
            fits = max(rad[1], 0.8 * sk.radius[chain[0]])                    # (never wider than the wood it leaves)
            rad[0], rad[1] = min(rad[1] * 1.45, fits), min(rad[1] * 1.12, fits)   # the collar, half inside the parent
        r0 = rad[1]
        sides = max(3, int(round(min(28, 4 + r0 * 62) * (1.0, 0.55, 0.32)[m.lod])))
        if m.lod == 2 and len(pts) > 4:
            pick = sorted(set(range(0, len(pts), 2)) | {len(pts) - 1})
            pts, rad, chain = pts[pick], rad[pick], [chain[k] for k in pick]
        around = max(1, int(round(TAU * r0 / tile)))
        tangent = np.gradient(pts, axis=0)
        tangent /= np.linalg.norm(tangent, axis=1, keepdims=True)
        side = tg.perpendicular(tangent[0])
        a = np.arange(sides) * TAU / sides
        grid, run = [], np.concatenate([[0.0], np.cumsum(np.linalg.norm(np.diff(pts, axis=0), axis=1))])
        for k, p in enumerate(pts):
            side = norm(side - tangent[k] * float(side @ tangent[k]))
            other = np.cross(tangent[k], side)
            s, thick = run[k], min(1.0, max(0.0, (rad[k] - 0.03) / 0.12))
            wave = (0.55 * np.abs(np.sin(1.5 * a + 0.55 * s + phases[0])) + 0.45 * np.abs(np.sin(2.5 * a - 0.8 * s + phases[1])) - 0.62
                    + 0.35 * np.cos(2 * a + 1.3 * s + phases[2])) * flutes * 1.6
            swell = 0.2 * math.sin(2.1 * s + phases[3]) * math.sin(0.9 * s + phases[4])
            r = rad[k] * (1.0 + thick * (wave + swell))
            if chain[k] in joints:
                r = r * (1.0 + 0.16 * min(1.0, joints[chain[k]] / max(rad[k], 1e-6)))
            if foot:
                h = math.exp(-max(p[1], 0.0) / 0.32)
                r = r * (1.0 + flare * h * (0.55 + 0.6 * np.abs(np.sin(2.5 * a + phases[2]))))
            grid.append(p + np.cos(a)[:, None] * side * r[:, None] + np.sin(a)[:, None] * other * r[:, None])
        grid = np.array(grid)
        normals = np.cross(np.roll(grid, -1, axis=1) - np.roll(grid, 1, axis=1), np.gradient(grid, axis=0))
        normals /= np.maximum(np.linalg.norm(normals, axis=2, keepdims=True), 1e-9)
        rows = []
        for k in range(len(grid)):
            row = []
            for q in range(sides + 1):
                v = m.vert(from_yup(grid[k, q % sides]), (q / sides * around, run[k] / tile))
                m.n[v] = from_yup(normals[k, q % sides])
                row.append(v)
            rows.append(row)
        for low, high in zip(rows, rows[1:]):
            for q in range(sides):
                m.face(bark, low[q], low[q + 1], high[q + 1], high[q])


#: The camp thorn as drawn: X to the right of the picture it was made for, Y up, Z towards the viewer; metres.
#: Its limbs: (where each starts: a limb and a point of it, or None at the ground), then (x, y, z, radius) from there out.
CAMP_LIMBS = {
    "trunk": (None, ((0.0, -0.25, 0.0, 0.40), (-0.05, 0.6, 0.0, 0.35), (0.12, 1.35, 0.03, 0.33), (0.32, 2.05, 0.0, 0.32), (0.42, 2.45, 0.0, 0.31))),
    "arm": (("trunk", -1), ((0.80, 3.05, 0.10, 0.235), (1.35, 3.85, 0.25, 0.205), (2.05, 4.5, 0.35, 0.175), (2.95, 4.85, 0.30, 0.135), (3.9, 5.25, 0.15, 0.095), (4.8, 5.5, 0.1, 0.018))),
    "arm rise": (("arm", 8), ((1.75, 4.85, -0.05, 0.13), (2.0, 5.5, -0.35, 0.105), (2.7, 6.05, -0.7, 0.075), (3.5, 6.4, -0.9, 0.018))),
    "arm twig": (("arm", 14), ((3.4, 5.4, 0.75, 0.07), (3.9, 5.75, 1.1, 0.018))),
    "mast": (("trunk", -2), ((0.25, 3.1, -0.12, 0.215), (0.45, 3.9, -0.25, 0.18), (0.35, 4.7, -0.3, 0.145), (0.75, 5.5, -0.35, 0.10), (1.4, 6.15, -0.4, 0.018))),
    "mast left": (("mast", 9), ((-0.1, 5.4, -0.1, 0.085), (-0.7, 6.1, 0.0, 0.018))),
    "left": (("trunk", -3), ((-0.25, 2.65, 0.2, 0.20), (-0.95, 3.35, 0.45, 0.17), (-1.55, 4.25, 0.5, 0.14), (-2.5, 4.85, 0.55, 0.10), (-3.7, 5.2, 0.5, 0.018))),
    "back": (("trunk", -2), ((0.35, 3.0, -0.6, 0.17), (0.75, 3.8, -1.5, 0.14), (0.85, 4.7, -2.5, 0.10), (1.3, 5.2, -3.7, 0.018))),
    "front": (("mast", 3), ((0.1, 4.1, 0.6, 0.13), (-0.15, 4.9, 1.5, 0.10), (0.1, 5.4, 2.7, 0.018))),
    "low": (("trunk", -3), ((0.95, 2.6, -0.35, 0.115), (1.6, 3.05, -0.75, 0.095), (2.3, 3.15, -1.0, 0.07), (3.2, 3.5, -1.2, 0.018))),
}
#: ... and its pads of leaves: (x, y, z of the middle, radius, half thickness).
CAMP_PADS = ((4.5, 5.85, 0.1, 1.55, 0.46), (3.3, 5.75, 0.8, 1.2, 0.38), (3.1, 6.65, -0.9, 1.7, 0.45), (1.9, 6.25, -0.4, 1.1, 0.4), (1.4, 6.95, -0.4, 1.5, 0.45),
             (-0.6, 6.55, 0.0, 1.5, 0.42), (-3.5, 5.55, 0.5, 1.8, 0.45), (-2.0, 5.45, 0.6, 1.1, 0.36), (1.3, 5.6, -3.6, 1.8, 0.45), (0.1, 5.8, 2.7, 1.7, 0.42),
             (3.0, 3.8, -1.2, 1.25, 0.46), (2.0, 3.65, -0.95, 0.85, 0.34))


@species("camp_thorn", "Vachellia sp.", "large tree",
         "The big old thorn over the title scene's camp, to be stood under and looked up into: a stout, fluted trunk that "
         "forks at head height into heavy limbs, one of them reaching far out to the side, each ending in pads of leaves "
         "of its own with the sky between them.", seeds=(1, 4))
def camp_thorn(m, rnd):
    tg = _tg()
    sk = tg.Skeleton()
    flip = 1.0 if rnd.random() < 0.5 else -1.0      # (the seeds are chosen so that the second is the other way round)
    top, reach = 7.4, 6.0
    made, sources = {}, []
    for name, (origin, points) in CAMP_LIMBS.items():
        points = np.array(points)
        points[1:, :3] += np.array([[rnd.gauss(0, 0.05) for _ in range(3)] for _ in points[1:]])
        points[:, 0] *= flip
        if origin:
            start = made[origin[0]][origin[1]]
            points = np.concatenate([[np.append(sk.pos[start], points[0, 3] * 1.05)], points])
            line, parent = spline(points, 0.2)[1:], start
        else:
            line, parent = spline(points, 0.2), -1
        nodes, bends = [], [(rnd.uniform(0, TAU), rnd.uniform(2.2, 3.4), rnd.uniform(0, TAU), rnd.uniform(5.0, 7.0)) for _ in range(3)]
        for k, (x, y, z, r) in enumerate(line):
            s, rise = k * 0.2, min(1.0, k * 0.25)            # crooked, as old thorn wood is, but in long bends
            wander = [rise * (0.08 * math.sin(a + b * s) + 0.03 * math.sin(c + d * s)) for a, b, c, d in bends]
            parent = sk.add((x + wander[0], y + wander[1], z + wander[2]), parent, "trunk" if not origin else "limb", radius=1.25 * r, fixed=True)
            nodes.append(parent)
        made[name] = nodes
        if origin:
            sources += nodes[len(nodes) // 2:]
    pads = np.array(CAMP_PADS) * np.array([flip, 1, 1, 1, 1])
    wanted = []
    for x, y, z, r, h in pads:
        wanted += tg.sample_lens(rnd, int(60 + 120 * r * r), np.array([x, y, z]), r * 0.95, top=h, bottom=h * 0.7, power=0.5)
    tg.space_colonize(sk, sources, wanted, step=0.27, influence=1.9, kill=0.29, tropism=(0, 0.04, 0), rnd=rnd, jitter=0.22)
    tg.pipe_radii(sk, 0.009, 2.2)
    tg.smooth(sk, 1, 0.4, keep=("trunk", "limb"))

    m.field = crown_field(top, 0.42, reach)
    gnarled_wood(m, sk, "bark_camp", 0.9, rnd, (0.011, 0.028, 0.07)[m.lod])
    m.trunk = (0.42, "bark_camp", 0.9)
    m.leaf_normals = True
    tipd = tg.tip_distance(sk)
    for i, (p, parent) in enumerate(zip(sk.pos, sk.parent)):
        if sk.tag[i] != "branch" or tipd[i] > 0.62:
            continue
        q = np.linalg.norm((p - pads[:, :3]) / pads[:, [3, 4, 3]], axis=1)
        x, y, z, r, h = pads[int(np.argmin(q))]
        out = norm(np.array([p[0] - x, 0.0, p[2] - z]) + 1e-6)
        light = min(1.0, max(0.0, 0.5 + 0.5 * (p[1] - y) / h))
        away = norm(np.array([(p[0] - x) / r, 0.35 + 0.8 * (p[1] - y) / h, (p[2] - z) / r]))
        along = norm(p - sk.pos[parent])
        for _ in range(rnd.choice((2, 3, 3))):
            d = norm(out * rnd.uniform(0.2, 1.0) + along * 0.7 + np.array([rnd.uniform(-0.7, 0.7), rnd.uniform(-0.25, 0.5), rnd.uniform(-0.7, 0.7)]))
            length = rnd.uniform(0.55, 0.85)
            up = norm(np.array([rnd.uniform(-0.5, 0.5), 1.0, rnd.uniform(-0.5, 0.5)]))
            first = len(m.v)
            blade(m, rnd.choice(("spray_umbrella_a", "spray_umbrella_b", "spray_umbrella_c", "spray_feather_a", "spray_feather_b")), from_yup(p - d * length * 0.15), from_yup(d), from_yup(up), length, "leaf_camp", segs=1,
                  cols=1, droop=rnd.uniform(0.05, 0.3), twist=0.0, col=leaf_tint(rnd, 0.1 + 0.9 * light, spread=0.14))
            n = from_yup(norm(away + 0.35 * up))
            for v in range(first, len(m.v)):
                m.n[v] = n
    m.field = None


@species("stink_bark", "Vachellia robusta", "large tree",
         "The stink-bark acacia, the other big thorn tree of the woodland: taller than the umbrella thorn, with "
         "stout limbs rising steeply into a deep, dense, round-topped crown.", seeds=(1, 2))
def stink_bark(m, rnd):
    top = rnd.uniform(10.0, 13.0)
    _tree(m, rnd, trunk_h=rnd.uniform(2.8, 3.8), trunk_r=rnd.uniform(0.3, 0.4), top=top, crown_r=5.5,
          sprays=("spray_feather_b", "spray_umbrella_a", "spray_feather_b"), card=(1.7, 2.4), ball=(rnd.uniform(4.6, 5.6), 3.0),
          attractors=1100, step=0.48, lead_out=(0.3, 0.55), leaders=(3, 5), per_node=(1, 2), reach=1.1, tint=(0.92, 0.95, 0.9))


@species("fever_tree", "Vachellia xanthophloea", "large tree",
         "The fever tree of swamp edges and river banks: a tall, slender, smooth trunk of powdery yellow-green, "
         "and an open, airy crown of rising branches with a thin layer of feathery leaves.", seeds=(1, 2))
def fever_tree(m, rnd):
    top = rnd.uniform(11.0, 14.0)
    _tree(m, rnd, trunk_h=rnd.uniform(4.0, 5.5), trunk_r=rnd.uniform(0.19, 0.26), top=top, crown_r=rnd.uniform(4.2, 5.2),
          sprays=("spray_feather_a", "spray_feather_a", "spray_feather_b"), card=(1.6, 2.2), bark="bark_fever", tile=1.3, lens=(1.4, 3.2),
          attractors=520, step=0.5, lead_out=(0.3, 0.6), leaders=(3, 4), per_node=(1, 2), reach=1.0, flare=0.15, skip=0.1, min_radius=0.018,
          tint=(1.05, 1.08, 0.9), power=0.5)


@species("desert_date", "Balanites aegyptiaca", "large tree",
         "The desert date, the lone tree of the open plain: a furrowed trunk under a rounded crown of tangled, "
         "drooping green twigs set with long green spines and small grey-green leaves. It stays green when "
         "the thorn trees are bare.", seeds=(1, 2))
def desert_date(m, rnd):
    top = rnd.uniform(6.5, 8.5)
    _tree(m, rnd, trunk_h=rnd.uniform(1.9, 2.6), trunk_r=rnd.uniform(0.2, 0.27), top=top, crown_r=3.6,
          sprays=("spray_date_a", "spray_date_b"), card=(1.5, 2.1), bark="bark_plated", tile=0.9, ball=(rnd.uniform(3.0, 3.8), 2.3),
          attractors=900, step=0.42, lead_out=(0.4, 0.75), flat=False, hang=0.9, per_node=(1, 2), reach=1.0, browse=top - 5.0)


@species("sausage_tree", "Kigelia africana", "large tree",
         "The sausage tree of the river banks: a thick trunk and a dense, round, dark crown, with grey fruits "
         "as long as a forearm hanging under it on cords.", seeds=(1, 2))
def sausage_tree(m, rnd):
    top = rnd.uniform(9.5, 12.5)
    sk = _tree(m, rnd, trunk_h=rnd.uniform(2.8, 3.6), trunk_r=rnd.uniform(0.4, 0.52), top=top, crown_r=5.5,
               sprays=("spray_sausage", "spray_sausage", "spray_oval_a"), card=(1.7, 2.3), bark="bark_plated", tile=1.2,
               ball=(rnd.uniform(4.8, 5.8), 3.3), attractors=1100, step=0.5, lead_out=(0.45, 0.8), leaders=(3, 5), flat=False, hang=0.55,
               per_node=(1, 2), reach=1.4, tint=(0.8, 0.9, 0.8))
    low = [i for i in range(len(sk.pos)) if sk.tag[i] != "trunk" and top - 6.0 < sk.pos[i][1] < top - 4.2 and math.hypot(sk.pos[i][0], sk.pos[i][2]) > 1.2]
    rnd.shuffle(low)
    for i in low[:rnd.randint(7, 11)]:      # the fruits
        if m.lod == 2:
            break
        at = from_yup(sk.pos[i])
        cord = rnd.uniform(0.7, 1.9)
        size = rnd.uniform(0.38, 0.6)
        girth = size * rnd.uniform(0.11, 0.14)
        with m.shoot(at, cord + size, power=1.0):
            tube(m, [at, at - UP * cord * 0.5, at - UP * cord], [0.012, 0.01, 0.01], "bark_plated", sides=3, tile=0.6, col=(0.7, 0.65, 0.5))
            body = [at - UP * (cord + size * f) for f in (0.0, 0.12, 0.4, 0.75, 0.95, 1.0)]
            tube(m, body, [girth * 0.35, girth * 0.8, girth, girth * 0.95, girth * 0.6, girth * 0.15], "bark_plated", sides=6, tile=0.5,
                 col=(0.8, 0.74, 0.58), cap=True)


@species("fig", "Ficus sycomorus", "large tree",
         "The sycamore fig of rivers and springs: a short, massive, pale yellowish trunk that flares at the "
         "foot, great limbs reaching out level, and a broad crown of big leathery leaves.", seeds=(1, 2))
def fig(m, rnd):
    top = rnd.uniform(9.0, 11.5)
    _tree(m, rnd, trunk_h=rnd.uniform(1.8, 2.5), trunk_r=rnd.uniform(0.6, 0.8), top=top, crown_r=7.5,
          sprays=("spray_fig", "spray_fig", "spray_oval_a"), card=(2.1, 2.8), bark="bark_fig", tile=1.6, ball=(rnd.uniform(6.5, 8.0), 3.3),
          attractors=800, step=0.6, lead_out=(0.8, 1.3), leaders=(4, 5), flat=False, hang=0.6, per_node=(1, 2), reach=1.2, flare=0.7,
          tint=(0.85, 0.95, 0.85), min_radius=0.03)


def _small_thorn(m, rnd, sprays, skip=0.0, tint=(1.0, 1.0, 1.0)):
    top = rnd.uniform(3.6, 5.4)
    _tree(m, rnd, trunk_h=rnd.uniform(0.35, 0.7), trunk_r=rnd.uniform(0.09, 0.13), top=top, crown_r=rnd.uniform(2.3, 3.1), sprays=sprays,
          card=(1.2, 1.7), bark="bark_plated", tile=0.6, lens=(0.6, 1.3), attractors=420, step=0.36, leaders=(2, 4), lead_out=(0.35, 0.8),
          per_node=(1, 2), reach=0.8, flare=0.2, tip_r=0.01, min_radius=0.014, stems=3, skip=skip, tint=tint, power=0.4)


@species("small_thorn", "Senegalia senegal, Vachellia hockii, V. seyal", "small tree",
         "The small thorn trees that make up most of the woodland by number: several thin stems from the "
         "ground, and an open, ragged crown twice a man's height.", seeds=(1, 2, 3))
def small_thorn(m, rnd):
    _small_thorn(m, rnd, ("spray_umbrella_c", "spray_feather_b", "spray_umbrella_c"))


@species("small_thorn_bare", "Senegalia senegal, Vachellia hockii, V. seyal (dry season)", "small tree",
         "The same small thorn tree in the dry season: leafless, a grey net of twigs and white thorns.", seeds=(1, 2))
def small_thorn_bare(m, rnd):
    _small_thorn(m, rnd, ("spray_bare_a", "spray_bare_b"))


def _corkwood(m, rnd, sprays, skip):
    top = rnd.uniform(3.0, 4.4)
    _tree(m, rnd, trunk_h=rnd.uniform(0.8, 1.3), trunk_r=rnd.uniform(0.16, 0.23), top=top, crown_r=2.2, sprays=sprays, card=(0.9, 1.3),
          bark="bark_pale", tile=0.7, ball=(rnd.uniform(1.9, 2.5), 1.3), attractors=260, step=0.4, leaders=(3, 4), lead_out=(0.6, 1.1),
          per_node=(1, 2), reach=0.7, flat=False, hang=0.25, flare=0.25, tip_r=0.02, min_radius=0.018, skip=skip, sag=0.0)


@species("corkwood", "Commiphora africana, C. schimperi", "small tree",
         "A corkwood: a stout, pale trunk with papery peeling bark and thick, stubby, angular branches, in "
         "thin leaf for a few weeks after rain.", seeds=(1, 2))
def corkwood(m, rnd):
    _corkwood(m, rnd, ("spray_cork_a", "spray_cork_b"), 0.1)


@species("corkwood_bare", "Commiphora africana, C. schimperi (dry season)", "small tree",
         "The corkwood as it stands most of the year: bare.", seeds=(1, 2))
def corkwood_bare(m, rnd):
    _corkwood(m, rnd, ("twig_a", "twig_b", "twig_c"), 0.25)


@species("dead_tree", "a dead thorn tree", "large tree",
         "A thorn tree killed by elephants or fire and left standing: bleached limbs, the fine twigs long gone.", seeds=(1, 2))
def dead_tree(m, rnd):
    top = rnd.uniform(5.0, 7.0)
    _tree(m, rnd, trunk_h=rnd.uniform(1.8, 2.6), trunk_r=rnd.uniform(0.2, 0.28), top=top, crown_r=rnd.uniform(3.5, 4.8),
          sprays=("twig_a", "twig_b", "twig_c"), card=(0.9, 1.4), bark="bark_dead", tile=0.9, lens=(0.7, 1.4), attractors=380, step=0.45,
          lead_out=(0.5, 0.95), flat=False, hang=0.1, per_node=(0, 1), reach=0.6, skip=0.45, tip_r=0.014, min_radius=0.025, influence=8.0)


@species("whistling_thorn", "Vachellia drepanolobium", "small tree",
         "The whistling thorn of the clay plains: a thin, nearly leafless stem and a few stiff branches set "
         "with long white thorns, many swollen at the base into black bulbs where ants live.", seeds=(1, 2, 3))
def whistling_thorn(m, rnd):
    h = rnd.uniform(1.8, 3.2)
    r = rnd.uniform(0.035, 0.055)
    az = rnd.uniform(0, TAU)
    pts, top = arc((0, 0, -0.1), heading(az, math.radians(rnd.uniform(80, 88))), h, rnd.uniform(0.05, 0.2), 8)
    tube(m, pts, [r * (1.0 - 0.7 * k / 8) for k in range(9)], "bark_plated", sides=6, tile=0.4)
    m.trunk = (r * 1.3, "bark_plated", 0.4)
    sprays = ("spray_whistle_a", "spray_whistle_b")

    def card(at, d, length):
        roll = rnd.uniform(-1.3, 1.3)
        blade(m, rnd.choice(sprays), at, d, rot(side_of(d), d, roll), length, segs=2, cols=2, droop=rnd.uniform(-0.1, 0.2), fold=rnd.uniform(0.0, 0.2),
              col=leaf_tint(rnd, 1.0, spread=0.08))

    for k in range(rnd.randint(13, 18)):
        f = rnd.uniform(0.2, 0.95)
        i = min(7, int(f * 8))
        origin = pts[i] + (pts[i + 1] - pts[i]) * (f * 8 - i)
        length = rnd.uniform(0.6, 1.4) * (1.15 - 0.55 * f)
        d0 = heading(az + k * 2.4 + rnd.uniform(-0.4, 0.4), math.radians(rnd.uniform(20, 55)))
        with m.shoot(origin, length + 0.5):
            bp, bd = arc(origin, d0, length, -rnd.uniform(0.1, 0.4), 3)
            br = r * (1.0 - 0.7 * f) * 0.6
            tube(m, bp, [br, br * 0.8, br * 0.6, br * 0.4], "bark_plated", sides=4, tile=0.4)
            card(bp[-1] - bd * 0.1, bd, rnd.uniform(0.75, 1.05))
            if rnd.random() < 0.85:
                card(bp[1], norm(bd + heading(rnd.uniform(0, TAU)) * 0.8), rnd.uniform(0.5, 0.75))
    with m.shoot(pts[6], 1.2):
        card(pts[-1] - top * 0.15, top, rnd.uniform(0.7, 0.95))
        card(pts[-2], norm(top + heading(rnd.uniform(0, TAU)) * 0.7), rnd.uniform(0.6, 0.8))


def ribbed(m, pts, radius, ribs=4, joint=0.55, spin=0.0):
    """A succulent stem along ``pts``: a star section of ``ribs`` spiny ridges, pinched in at every joint.

    radius: out to the ridges, one per point. joint: metres between the pinches. Mapped to the ``rib``
    sprite: the valley at one edge, the spiny ridge at the other.
    """
    rec = pl.sprites()["rib"]
    u0, v0, u1, v1 = rec["uv"]
    pts = [np.asarray(p, dtype=np.float64) for p in pts]
    # walk the path in joints
    lengths = [float(np.linalg.norm(b - a)) for a, b in zip(pts, pts[1:])]
    total = sum(lengths)
    n = max(1, round(total / (joint * (1, 2, 4)[m.lod])))
    ribs = ribs if m.lod < 2 else 3
    rows = (0.0, 0.5, 1.0) if m.lod == 0 else (0.0, 1.0)

    def at(s):
        d = s * total
        for i, ln in enumerate(lengths):
            if d <= ln or i == len(lengths) - 1:
                f = min(1.0, d / max(ln, 1e-9))
                return pts[i] + (pts[i + 1] - pts[i]) * f, norm(pts[i + 1] - pts[i]), radius[i] + (radius[i + 1] - radius[i]) * f
            d -= ln

    for j in range(n):
        rings = []
        for f in rows:
            p, t, r = at((j + f) / n)
            a = side_of(t)
            b = np.cross(t, a)
            pinch = 1.0 if f == 0.5 or m.lod else 0.82
            ring = []
            for k in range(2 * ribs + 1):
                ang = spin + math.pi * k / ribs
                rr = r * pinch * (1.0 if k % 2 else 0.5)
                ring.append(m.vert(p + (a * math.cos(ang) + b * math.sin(ang)) * rr, (u1 if k % 2 else u0, v0 + (v1 - v0) * f),
                                   wind=(0.0, 0.0, 0.0)))
            rings.append(ring)
        for a_, b_ in zip(rings, rings[1:]):
            for k in range(2 * ribs):
                m.face("leaf_broad", a_[k], a_[k + 1], b_[k + 1], b_[k])
    p, t, r = at(1.0)   # a blunt tip
    a = side_of(t)
    b = np.cross(t, a)
    tip = m.vert(p + t * r * 0.5, (u0, v1), wind=(0.0, 0.0, 0.0))
    ring = [m.vert(p + (a * math.cos(spin + math.pi * k / ribs) + b * math.sin(spin + math.pi * k / ribs)) * r * 0.82 * (1.0 if k % 2 else 0.5),
                   (u1 if k % 2 else u0, v0 + (v1 - v0) * 0.8), wind=(0.0, 0.0, 0.0)) for k in range(2 * ribs + 1)]
    for k in range(2 * ribs):
        m.face("leaf_broad", ring[k], ring[k + 1], tip)


@species("candelabra", "Euphorbia candelabrum", "large tree",
         "The candelabra euphorbia of the kopjes and termite mounds: a short woody trunk carrying a crown of "
         "leafless, jointed, four-ribbed green arms that curve out and then stand straight up.", seeds=(1, 2))
def candelabra(m, rnd):
    h = rnd.uniform(1.6, 2.4)
    r = rnd.uniform(0.2, 0.28)
    tube(m, [(0, 0, -0.2), (0, 0, h * 0.5), (0, 0, h)], [r * 1.15, r, r * 0.85], "bark_plated", sides=9, tile=0.9)
    m.trunk = (r, "bark_plated", 0.9)
    top = h + rnd.uniform(4.0, 5.5)
    az0 = rnd.uniform(0, TAU)

    def arm(start, d, length, radius, level):
        pts, t = arc(start, d, length, 1.15 if level == 0 else 0.5, 6, toward=UP)
        rise = max(0.3, top - pts[-1][2] - rnd.uniform(0.0, 0.8) - level * 0.3)
        if level >= 2 or m.lod == 2 and level >= 1:
            pts.append(pts[-1] + norm(t + UP * 2.0) * rise)
            ribbed(m, pts, [radius] * 6 + [radius * 0.9, radius * 0.8], spin=rnd.uniform(0, 1))
            return
        ribbed(m, pts, [radius] * 7, spin=rnd.uniform(0, 1))
        kids = rnd.randint(1, 2) if level else rnd.randint(2, 3)
        for k in range(kids):
            a = math.atan2(d[1], d[0]) + TAU * k / kids + rnd.uniform(-0.5, 0.5)
            arm(pts[-1] - t * radius, heading(a, math.radians(rnd.uniform(35, 60))), rnd.uniform(0.5, 0.9), radius * 0.92, level + 1)

    n = rnd.randint(3, 5)
    for k in range(n):
        a = az0 + TAU * (k + rnd.uniform(-0.25, 0.25)) / n
        arm(np.array([0.0, 0.0, h - 0.15 * rnd.random()]), heading(a, math.radians(rnd.uniform(10, 30))), rnd.uniform(1.0, 1.7), rnd.uniform(0.075, 0.095), 0)


# ------------------------------------------------------------------------------------------------ shrubs


def _bush(m, rnd, height, stems, sprays, card, per_stem, bark="bark_plated", lean=(10, 40), bend=0.2, stem_r=0.03, level=False, hang=0.3,
          tint=(1.0, 1.0, 1.0), forks=(1, 2), foot=0.12, up=(0.0, 0.7), tile=0.4):
    """A shrub: stems from the ground, each forking once or twice, with spray cards along their upper halves.

    lean: degrees from upright. bend: how far the stems arch over (negative: they straighten up).
    level: lay the cards level (a thorn bush's pads) instead of pointing them up and out.
    """
    az0 = rnd.uniform(0, TAU)

    def cards(pts, count, a, depth):
        for j in range(count):
            f = 1.0 - rnd.random() ** 1.2 * 0.8
            i = min(len(pts) - 2, int(f * (len(pts) - 1)))
            at = pts[i] + (pts[i + 1] - pts[i]) * (f * (len(pts) - 1) - i)
            d = norm(heading(a + rnd.uniform(-1.8, 1.8)) + UP * (rnd.uniform(-0.1, 0.15) if level else rnd.uniform(*up) * (0.4 + 0.6 * f)))
            col = _tinted(leaf_tint(rnd, depth * (0.7 + 0.3 * f), spread=0.1), tint)
            blade(m, rnd.choice(sprays), at - d * 0.05, d, UP, rnd.uniform(*card), segs=2, cols=1, droop=hang * rnd.uniform(0.3, 1.2),
                  fold=rnd.uniform(0.0, 0.15), twist=rnd.uniform(-0.3, 0.3), col=col)

    for s in range(stems):
        a = az0 + TAU * (s + rnd.uniform(-0.3, 0.3)) / stems
        tilt = math.radians(rnd.uniform(*lean))
        length = height * rnd.uniform(0.8, 1.08)
        start = heading(a) * rnd.uniform(0.0, foot) - UP * 0.05
        with m.shoot(start, length):
            pts, d = arc(start, heading(a, math.pi / 2 - tilt), length, bend, 5)
            r0 = stem_r * rnd.uniform(0.8, 1.2)
            tube(m, pts, [r0 * (1.0 - 0.7 * k / 5) for k in range(6)], bark, sides=5, tile=tile)
            cards(pts[2:], per_stem, a, 1.0)
            for _ in range(rnd.randint(*forks)):
                i = rnd.randint(1, 3)
                fa = a + rnd.choice((-1, 1)) * rnd.uniform(0.5, 1.3)
                fp, _fd = arc(pts[i], heading(fa, math.pi / 2 - tilt - rnd.uniform(0.1, 0.5)), length * rnd.uniform(0.35, 0.6), bend, 3)
                tube(m, fp, [r0 * 0.55, r0 * 0.45, r0 * 0.33, r0 * 0.2], bark, sides=4, tile=tile)
                cards(fp[1:], max(1, per_stem // 2), fa, 0.9)


@species("sicklebush", "Dichrostachys cinerea", "shrub",
         "Sicklebush, the thorn thicket that takes over grazed-out ground: several crooked stems under a low, "
         "flattish, tangled crown of feathery leaves.", seeds=(1, 2, 3))
def sicklebush(m, rnd):
    _bush(m, rnd, rnd.uniform(2.2, 3.4), rnd.randint(5, 6), ("spray_umbrella_c", "spray_feather_b", "spray_umbrella_a"), (1.0, 1.5), 7,
          lean=(10, 40), bend=0.4, stem_r=0.045, level=True, hang=0.15)


@species("croton", "Croton dichogamus", "shrub",
         "The croton of the ridge thickets: a loose, upright bush of thin stems with narrow grey-green "
         "leaves, many of them turned orange.", seeds=(1, 2, 3))
def croton(m, rnd):
    _bush(m, rnd, rnd.uniform(1.9, 3.0), rnd.randint(5, 7), ("spray_croton_a", "spray_croton_b"), (0.8, 1.15), 9, bark="bark_pale",
          lean=(5, 28), bend=-0.1, stem_r=0.022, hang=0.35, up=(0.3, 1.2))


@species("guarri", "Euclea divinorum", "shrub",
         "Magic guarri: a dense, rounded, evergreen bush, dark green all year, that grows into thickets "
         "along drainage lines and round termite mounds.", seeds=(1, 2, 3))
def guarri(m, rnd):
    _bush(m, rnd, rnd.uniform(1.8, 2.8), rnd.randint(7, 9), ("spray_oval_a", "spray_oval_b"), (0.95, 1.35), 10, lean=(5, 35), bend=0.4,
          stem_r=0.03, hang=0.5, tint=(0.78, 0.86, 0.78), up=(-0.5, 0.8))


#: the thicket atlas's two cards, each a mass of sprays (``export.write_thicket_atlas`` draws them)
CLUMPS = {"clump_a": {"aspect": 1.0, "atlas": "thicket", "pivot": 0.0, "uv": [0.004, 0.008, 0.496, 0.992]},
          "clump_b": {"aspect": 1.0, "atlas": "thicket", "pivot": 0.0, "uv": [0.504, 0.008, 0.996, 0.992]}}


def _lumps(m, rnd, height, spread, count):
    """The rounded bodies of a thicket: [(centre, radii)], one in the middle and the rest leaning on it."""
    lumps = [(np.array([0.0, 0.0, height * 0.42]), np.array([spread * 0.36, spread * 0.34, height * 0.55]))]
    a0 = rnd.uniform(0, TAU)
    for k in range(count - 1):
        a = a0 + TAU * (k + rnd.uniform(-0.25, 0.25)) / (count - 1)
        h = height * rnd.uniform(0.5, 0.86)
        r = spread * rnd.uniform(0.20, 0.29)
        lumps.append((heading(a) * (spread * 0.5 - r * 0.9) + UP * h * 0.4, np.array([r, r * rnd.uniform(0.85, 1.15), h * 0.58])))
    return lumps


@species("thicket", "Carissa, Euclea and Rhus", "shrub",
         "Evergreen thicket: num-num, guarri and karee grown into one rounded, closed clump down to the ground. What makes the "
         "veld dark from afar. Its heart is an opaque lumpy body, under cards that each hold a mass of leaves.", seeds=(1, 2, 3, 4))
def thicket(m, rnd):
    height, spread = rnd.uniform(1.9, 2.9), rnd.uniform(3.6, 5.2)
    lumps = _lumps(m, rnd, height, spread, 5)
    tint = (rnd.uniform(0.80, 0.98), rnd.uniform(0.86, 0.95), rnd.uniform(0.66, 0.82))
    bumps = [(heading(rnd.uniform(0, TAU), rnd.uniform(-0.3, 1.4)), rnd.uniform(0.06, 0.20)) for _ in range(9)]
    level = m.lod

    def buried(p, own, share):
        return any(k != own and np.linalg.norm((p - c) / r) < share for k, (c, r) in enumerate(lumps))

    def shade(p):        # dark at the foot and where the clump folds in
        return 0.34 + 0.66 * min(1.0, max(0.0, float(p[2]) / height)) ** 0.8

    # The heart.
    around, up = ((10, 5), (8, 4), (6, 3))[level]
    fill = (0.66, 0.67, 0.70)[level]
    for own, (c, r) in enumerate(lumps):
        grid = []
        for i in range(up + 1):
            e = -0.75 + (math.pi / 2 + 0.75) * i / up
            row = []
            for j in range(around + 1):
                d = heading(TAU * (j % around) / around + 0.4 * own, e)
                swell = 1.0 + sum(w * max(0.0, float(np.dot(d, b))) ** 6 for b, w in bumps) - 0.06
                p = c + d * r * fill * swell
                p[2] = max(p[2], -0.08)
                k = m.vert(p, ((j / around * TAU * r[0] + own * 0.37) / 1.6, p[2] / 1.6 + 0.5 * math.cos(e)), _tinted((shade(p) * (0.4, 0.42, 0.5)[level],) * 3, tint),
                           (0.25 * max(0.0, p[2]) / height, 0.0, 0.1 * own))
                m.n[k] = norm(d / r + UP * 0.15)
                row.append((k, p))
            grid.append(row)
        for i in range(up):
            for j in range(around):
                quad = (grid[i][j], grid[i][j + 1], grid[i + 1][j + 1], grid[i + 1][j])
                if all(p[2] < 0.0 for _, p in quad) or all(buried(p, own, 0.6) for _, p in quad):
                    continue
                ids = [k for k, _ in quad]
                m.face("leafage", *(ids if i < up - 1 else ids[:3]))

    # The leaves: whole masses of them to a card, laid over it like scales that lift at their upper edges.
    pl.sprites().update(CLUMPS)
    m.keep, m.grow = 1.1, 1.0                    # (the levels' own numbers of cards, not thinned again)
    total, length = ((230, (0.65, 1.0)), (120, (0.85, 1.25)), (42, (1.4, 1.9)))[level]
    size = [float(r[0] * r[2]) for _, r in lumps]
    for own, (c, r) in enumerate(lumps):
        count = max(3, round(total * size[own] / sum(size)))
        for k in range(count):
            z = 1.0 - (k + 0.5) / count * 1.45
            d = heading(k * 2.39996 + own, math.asin(max(-0.6, min(1.0, z))))
            p = c + d * r * rnd.uniform(0.80, 0.98)
            if p[2] < 0.0 or buried(p, own, 0.84):
                continue
            out = norm(d / r)
            along = norm(UP * 0.8 + heading(rnd.uniform(0, TAU), 0.0) * 0.9 + out * rnd.uniform(0.2, 1.0))
            along = norm(along - out * float(np.dot(along, out)) + out * rnd.uniform(0.2, 1.4))
            first = len(m.v)
            long = rnd.uniform(*length)
            # (one quad to a card at level 2: 36 cards at the cost of 18)
            blade(m, rnd.choice(tuple(CLUMPS)), p - along * long * 0.5, along, out, long, segs=2, cols=1, droop=0.5 * rnd.uniform(0.2, 1.2),
                  fold=0.0, twist=rnd.uniform(-0.3, 0.3), col=_tinted(leaf_tint(rnd, shade(p) * 1.7 - 0.7, spread=0.08), tint))
            for i in range(first, len(m.v)):     # lit as the clump's surface, not each card for itself
                m.n[i] = norm(norm((np.array(m.v[i]) - c) / r) + UP * 0.2)


@species("raisin_bush", "Grewia spp.", "shrub",
         "A raisin bush: a fountain of thin arching canes with light green leaves, the usual shrub on a "
         "termite mound.", seeds=(1, 2, 3))
def raisin_bush(m, rnd):
    _bush(m, rnd, rnd.uniform(1.5, 2.4), rnd.randint(7, 9), ("spray_oval_b", "spray_cork_a", "spray_oval_a"), (0.7, 1.0), 9, bark="bark_pale",
          lean=(5, 30), bend=0.8, stem_r=0.014, hang=0.5, tint=(1.12, 1.1, 0.9), forks=(0, 1), up=(-0.6, 0.5))


@species("thorn_sapling", "young Vachellia", "low",
         "Thorn regrowth: a knee-to-head-high sapling held down by fire and browsing, more thorn than leaf.", seeds=(1, 2, 3))
def thorn_sapling(m, rnd):
    _bush(m, rnd, rnd.uniform(0.7, 1.6), rnd.randint(2, 3), ("spray_whistle_a", "spray_umbrella_c", "spray_umbrella_c"), (0.5, 0.75), 4,
          lean=(3, 25), bend=0.1, stem_r=0.012, hang=0.2, forks=(1, 2), foot=0.04, up=(0.2, 1.0))


@species("dwarf_shrub", "Maerua, Indigofera and other knee-high shrubs", "low",
         "A dwarf shrub of the short-grass plains: a knee-high cushion of small leaves.", seeds=(1, 2, 3))
def dwarf_shrub(m, rnd):
    _bush(m, rnd, rnd.uniform(0.3, 0.5), rnd.randint(6, 7), ("spray_oval_a", "spray_cork_a", "spray_date_a"), (0.34, 0.48), 5, lean=(10, 50),
          bend=0.3, stem_r=0.006, hang=0.4, forks=(0, 0), foot=0.05, tint=(0.95, 1.0, 0.9), up=(-0.4, 0.8))


@species("aloe", "Aloe secundiflora and kin", "low",
         "An aloe: a ground rosette of thick grey-green leaves with toothed red-brown edges.", seeds=(1, 2))
def aloe(m, rnd):
    n = rnd.randint(15, 20)
    for k in range(n):
        f = k / (n - 1)             # 0 the newest, upright in the middle; 1 the oldest, lying out
        a = k * 2.39996 + rnd.uniform(-0.15, 0.15)
        elev = math.radians(82 - 62 * f ** 0.8 + rnd.uniform(-5, 5))
        d = heading(a, elev)
        length = rnd.uniform(0.34, 0.5) * (0.6 + 0.4 * math.sin(math.pi * (0.25 + 0.75 * f)))
        blade(m, "aloe_leaf", heading(a) * 0.03 * f + UP * 0.02 * (1 - f), d, norm(UP - d * float(np.dot(UP, d)) + heading(a) * -0.2 * (1 - f)), length,
              segs=3, cols=2, droop=rnd.uniform(-0.45, -0.1), fold=0.45, col=_tinted(leaf_tint(rnd, 0.6 + 0.4 * f, spread=0.06), (1.0, 1.0, 1.0)))


@species("wild_sisal", "Sansevieria ehrenbergii and kin", "low",
         "Wild sisal: a clump of stiff, upright, banded sword leaves, on rock and old termite mounds.", seeds=(1, 2))
def wild_sisal(m, rnd):
    for c in range(rnd.randint(2, 3)):
        centre = heading(rnd.uniform(0, TAU)) * rnd.uniform(0.0, 0.22) * (c > 0)
        for k in range(rnd.randint(4, 6)):
            a = k * 2.39996 + c + rnd.uniform(-0.3, 0.3)
            d = heading(a, math.radians(rnd.uniform(68, 87)))
            blade(m, "sisal_leaf", centre + heading(a) * 0.02, d, norm(-heading(a) + UP * 0.3), rnd.uniform(0.55, 1.0), segs=3, cols=2,
                  droop=rnd.uniform(-0.15, 0.1), fold=0.4, twist=rnd.uniform(-0.5, 0.5), col=leaf_tint(rnd, 0.9, spread=0.06))


@species("termite_mound", "a Macrotermes mound", "low",
         "A termite mound: a man-high cone of hard red earth with a turret or two, the island the thicket "
         "plants grow on.", seeds=(1, 2, 3))
def termite_mound(m, rnd):
    h = rnd.uniform(1.6, 2.9)
    R = h * rnd.uniform(0.55, 0.75)
    tile = 1.6
    p1, p2, p3 = rnd.uniform(0, TAU), rnd.uniform(0, TAU), rnd.uniform(0, TAU)

    def cone(centre, h, R, rings, sides, squash=1.0):
        rows = []
        for i in range(rings + 1):
            f = i / rings
            z = h * f - 0.15 * (1 - f)
            row = []
            for k in range(sides + 1):
                ang = TAU * k / sides
                bump = 1.0 + 0.2 * math.sin(2 * ang + p1 + f * 2.5) + 0.12 * math.sin(5 * ang + p2 - f * 4.0) + 0.06 * math.sin(11 * ang + p3 + f * 6.0)
                r = R * (max(0.0, 1.0 - f ** 1.8) ** 0.5 * (1.0 - 0.45 * f) + 0.1 * f) * bump
                shade = 0.72 + 0.28 * f
                row.append(m.vert(centre + np.array([math.cos(ang) * r, math.sin(ang) * r * squash, z]), (k / sides * round(TAU * R / tile + 1), z / tile),
                                  (shade, shade * 0.97, shade * 0.93), wind=(0.0, 0.0, 0.0)))
            rows.append(row)
        for a, b in zip(rows, rows[1:]):
            for k in range(sides):
                m.face("soil_mound", a[k], a[k + 1], b[k + 1], b[k])
        top = m.vert(centre + np.array([0.0, 0.0, h + R * 0.06]), (0.5, h / tile), (1.0, 0.97, 0.93), wind=(0.0, 0.0, 0.0))
        for k in range(sides):      # the blunt top
            m.face("soil_mound", rows[-1][k], rows[-1][k + 1], top)

    rings, sides = ((7, 12), (4, 8), (3, 6))[m.lod]
    cone(np.zeros(3), h, R, rings, sides, squash=rnd.uniform(0.8, 1.0))
    for k in range(rnd.randint(1, 2) if m.lod < 2 else 0):
        a = rnd.uniform(0, TAU)
        cone(heading(a) * R * rnd.uniform(0.3, 0.5) + UP * h * 0.2, h * rnd.uniform(0.45, 0.75), R * rnd.uniform(0.25, 0.36), rings - 2, max(5, sides - 4))
    m.trunk = (R * 0.6, "soil_mound", tile)
