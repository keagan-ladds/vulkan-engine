#!/usr/bin/env python3
"""Draw the homestead blueprint (layout.py) as PNG drawings, to eyeball it without Blender.

Needs Pillow, no bpy. Everything drawn here is read from layout.py; if a drawing looks wrong,
the blueprint is wrong.

    python3 layout_plot.py DIR      # or: python3 layout.py --plot DIR

writes
    DIR/layout_plan.png    plan of the building and yard, +X to the right, +Y (the back) up
    DIR/layout_front.png   front (north) elevation, seen looking +Y
    DIR/layout_east.png    east (gable) elevation, seen looking +X; the front is on the right
    DIR/layout_site.png    the wider site: trees, paths, cameras, sun
"""
from __future__ import annotations

import math
import os
import sys
from typing import Callable, List, Sequence, Tuple

from PIL import Image, ImageDraw, ImageFont

import layout as L

INK = (40, 36, 32)
GRID = (200, 205, 215)
WALL = (150, 97, 58)
TIMBER = (110, 82, 55)
DECK = (226, 208, 178)
STONE = (140, 130, 120)
ROOF = (60, 100, 160)
RAIL = (205, 110, 30)
PROP = (20, 120, 110)
PLANT = (70, 130, 50)
CAM = (190, 30, 60)
SUN = (230, 160, 0)
PAPER = (250, 248, 243)
GROUND = (236, 222, 205)


def _font(size: int):
    try:
        return ImageFont.load_default(size=size)
    except TypeError:                      # very old Pillow: fixed bitmap font
        return ImageFont.load_default()


class Sheet:
    """A drawing sheet with a world window (h0..h1 across, v0..v1 up) at `scale` pixels per metre."""

    def __init__(self, h0: float, h1: float, v0: float, v1: float, scale: float, title: str):
        self.h0, self.v1, self.scale = h0, v1, scale
        self.w, self.h = int((h1 - h0) * scale), int((v1 - v0) * scale)
        self.img = Image.new("RGB", (self.w, self.h), PAPER)
        self.d = ImageDraw.Draw(self.img)
        self.small, self.normal, self.big = _font(12), _font(14), _font(20)
        self.d.text((10, 8), title, fill=INK, font=self.big)

    def px(self, h: float, v: float) -> Tuple[float, float]:
        return ((h - self.h0) * self.scale, (self.v1 - v) * self.scale)

    def line(self, pts: Sequence[Tuple[float, float]], fill=INK, width: int = 1, dash: float = 0.0, closed: bool = False):
        pts = list(pts) + ([pts[0]] if closed else [])
        for a, b in zip(pts, pts[1:]):
            if dash <= 0:
                self.d.line([self.px(*a), self.px(*b)], fill=fill, width=width)
                continue
            n = max(int(math.dist(a, b) / dash), 1)
            for i in range(0, n, 2):
                p = (a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n)
                q = (a[0] + (b[0] - a[0]) * (i + 1) / n, a[1] + (b[1] - a[1]) * (i + 1) / n)
                self.d.line([self.px(*p), self.px(*q)], fill=fill, width=width)

    def poly(self, pts: Sequence[Tuple[float, float]], fill=None, outline=INK, width: int = 1):
        self.d.polygon([self.px(*p) for p in pts], fill=fill)
        if outline is not None:
            self.line(pts, outline, width, closed=True)

    def rect(self, h0: float, v0: float, h1: float, v1: float, fill=None, outline=INK, width: int = 1):
        self.poly(((h0, v0), (h1, v0), (h1, v1), (h0, v1)), fill, outline, width)

    def circle(self, h: float, v: float, r: float, fill=None, outline=INK, width: int = 1):
        x, y = self.px(h, v)
        k = max(r * self.scale, 1.5)
        self.d.ellipse([x - k, y - k, x + k, y + k], fill=fill, outline=outline, width=width)

    def text(self, h: float, v: float, s: str, fill=INK, small: bool = True, anchor: str = "la"):
        self.d.text(self.px(h, v), s, fill=fill, font=self.small if small else self.normal, anchor=anchor)

    def arrow(self, a: Tuple[float, float], b: Tuple[float, float], fill=INK, width: int = 2):
        self.line((a, b), fill, width)
        ang = math.atan2(b[1] - a[1], b[0] - a[0])
        k = 12 / self.scale
        for da in (2.6, -2.6):
            self.line((b, (b[0] + k * math.cos(ang + da), b[1] + k * math.sin(ang + da))), fill, width)

    def save(self, path: str) -> str:
        self.img.save(path)
        return path


def _box(p: "L.Post") -> Tuple[float, float, float, float]:
    return (p.span_x()[0], p.span_y()[0], p.span_x()[1], p.span_y()[1])


def _draw_building_plan(s: Sheet, labels: bool) -> None:
    """Plinth, walls, posts, deck, railing, stairs, roofs, tower: the plan content shared by two sheets."""
    pl = L.plinth()
    for z in L.deck_zones():
        s.poly(z.polygon, fill=DECK, outline=TIMBER)
        xs, ys = [p[0] for p in z.polygon], [p[1] for p in z.polygon]
        step = 0.292                                   # every second board
        if z.board_dir == (0.0, 1.0):
            x = min(xs) + step
            while x < max(xs):
                y1 = L.DECK_BUTT_Y if x < L.DECK_INNER_EAST_X else L.DECK_INNER_FRONT_Y
                s.line(((x, min(ys)), (x, y1)), (205, 185, 150))
                x += step
        else:
            y = min(ys) + step
            while y < max(ys):
                s.line(((min(xs), y), (max(xs), y)), (205, 185, 150))
                y += step
    for m in L.deck_frame():
        if m.kind == "bearer":
            s.line((m.a[:2], m.b[:2]), (150, 120, 90), 3, dash=0.12)
    for st in L.stumps():
        if st.kind == "log":
            s.circle(st.x, st.y, st.size / 2, outline=TIMBER, width=2)
        else:
            s.rect(st.x - st.size / 2, st.y - st.size / 2, st.x + st.size / 2, st.y + st.size / 2, outline=STONE, width=2)
    s.rect(pl["outer"][0], pl["outer"][1], pl["outer"][2], pl["outer"][3], fill=(214, 208, 200), outline=STONE)
    s.rect(*pl["floor_rect"], fill=(228, 214, 196), outline=None)
    for w in L.wall_runs().values():
        lo, hi = sorted((w.face_out, w.face_in))
        cuts = sorted((o.u0, o.u1, o) for o in w.openings)
        u = -(L.FACE_OUT_X if w.axis == "x" else L.FACE_OUT_Y)
        end = -u
        segs = []
        for u0, u1, o in cuts:
            segs.append((u, u0))
            u = u1
            box = (u0, lo, u1, hi) if w.axis == "x" else (lo, u0, hi, u1)
            if o.bricked_up:
                s.rect(*box, fill=(190, 140, 100), outline=WALL)
            else:
                s.rect(*box, fill=(255, 255, 255), outline=WALL)
            if labels:
                c = ((u0 + u1) / 2, w.centre) if w.axis == "x" else (w.centre, (u0 + u1) / 2)
                s.text(c[0] + 0.45 * w.normal[0], c[1] + 0.45 * w.normal[1], o.id, fill=WALL, small=False, anchor="mm")
        segs.append((u, end))
        for a, b in segs:
            box = (a, lo, b, hi) if w.axis == "x" else (lo, a, hi, b)
            s.rect(*box, fill=WALL, outline=None)
    dd = L.door_details()
    hx, hy = dd["hinge_axis_xy"]
    ang = math.radians(180 - dd["leaf"]["open_deg"])
    s.line(((hx, hy), (hx + 0.85 * math.cos(ang), hy + 0.85 * math.sin(ang))), TIMBER, 3)
    for p in L.wall_posts():
        s.rect(*_box(p), fill=TIMBER, outline=INK)
    for m in L.plates_and_ties():
        if m.kind == "tie":
            s.line((m.a[:2], m.b[:2]), TIMBER, 1, dash=0.15)
    for b in L.rail_bays():
        s.line((b.a, b.b), RAIL, 4)
        if labels:
            mx, my = (b.a[0] + b.b[0]) / 2, (b.a[1] + b.b[1]) / 2
            off = (0, -0.22) if abs(b.a[1] - b.b[1]) < 1e-6 else (-0.3, 0)
            s.text(mx + off[0], my + off[1], b.name, fill=RAIL, anchor="mm")
    for p in L.veranda_posts():
        if p.round:
            s.circle(p.x, p.y, p.sx / 2, fill=TIMBER)
        else:
            s.rect(*_box(p), fill=TIMBER, outline=INK)
        if labels and p.name != "newel":
            s.text(p.x - 0.12, p.y - 0.12, p.name, anchor="rt", small=False)
    st = L.stairs()
    for z, nose, back in st["treads"]:
        s.rect(st["x"][0], nose, st["x"][1], back, fill=(214, 196, 168), outline=TIMBER)
    for fs in st["foot_stones"]:
        c, sz = fs["centre"], fs["size"]
        s.rect(c[0] - sz[0] / 2, c[1] - sz[1] / 2, c[0] + sz[0] / 2, c[1] + sz[1] / 2, outline=STONE)
    for bs in st["back_steps"]:
        c = bs["centre"]
        if "dia" in bs:
            s.circle(c[0], c[1], bs["dia"] / 2, outline=TIMBER, width=2)
        else:
            s.rect(c[0] - bs["size"][0] / 2, c[1] - bs["size"][1] / 2, c[0] + bs["size"][0] / 2, c[1] + bs["size"][1] / 2, outline=STONE, width=2)
    for pln in L.roof_planes().values():
        s.line([c[:2] for c in pln.corners], ROOF, 2, dash=0.18, closed=True)
    rh = L.ridge_and_hip()
    s.line([p[:2] for p in rh["ridge_line"]], ROOF, 3)
    s.line([p[:2] for p in rh["hip_line"]], ROOF, 3)
    tw = L.tank_tower()
    pr = tw["platform"]["rect"]
    s.rect(pr[0], pr[1], pr[2], pr[3], outline=TIMBER, width=2)
    s.circle(tw["centre"][0], tw["centre"][1], L.TANK_DIA / 2, outline=(47, 75, 76), width=3)
    for leg in tw["legs"]:
        s.circle(leg.a[0] + (leg.b[0] - leg.a[0]) * 0.19, leg.a[1] + (leg.b[1] - leg.a[1]) * 0.19, L.TOWER_LEG_DIA / 2, fill=TIMBER)
    s.line((tw["ladder"]["foot"][:2], tw["ladder"]["top"][:2]), TIMBER, 3)
    dp = L.dish_and_panel()
    dc = dp["dish"]["centre"]
    s.circle(dc[0], dc[1], L.DISH_DIA / 2, outline=PROP, width=2)
    pc, ps = dp["panel"]["centre"], dp["panel"]["size"]
    s.rect(pc[0] - ps[0] / 2, pc[1] - ps[1] / 2, pc[0] + ps[0] / 2, pc[1] + ps[1] / 2, outline=PROP, width=2)
    if labels:
        s.text(dc[0], dc[1], "dish", fill=PROP, anchor="mm")
        s.text(tw["centre"][0], tw["centre"][1], "tank", fill=(47, 75, 76), anchor="mm", small=False)


def _draw_yard(s: Sheet) -> None:
    yd = L.yard()
    s.poly(yd["swept_apron"], fill=GROUND, outline=None)
    c = yd["back_yard_swept"]
    s.circle(c["centre"][0], c["centre"][1], c["radius"], fill=GROUND, outline=None)
    s.rect(*yd["pad"], outline=(170, 150, 130))
    for pts in yd["paths"].values():
        s.line(pts, (215, 190, 160), max(int(yd["path_width"] * s.scale), 2))
    for a, b in yd["drip_trenches"].values():
        s.line((a, b), (150, 105, 70), 1, dash=0.1)
    s.line(yd["tyre_track"], (150, 140, 130), 1, dash=0.2)
    dpatch = yd["tap_damp_patch"]
    s.circle(dpatch["centre"][0], dpatch["centre"][1], dpatch["dia"] / 2, outline=(107, 65, 41))


def _draw_props(s: Sheet, labels: bool) -> None:
    for p in L.props():
        if p.rests_on.startswith(("on:", "hang", "wall")) and p.key not in ("washing_line",):
            if p.rests_on.startswith("on:"):
                s.circle(p.pos[0], p.pos[1], max(p.size[0], 0.06) / 2, outline=(120, 170, 165))
            continue
        b = p.aabb()
        col = PROP if p.rests_on in ("deck", "ground", "under_deck") else (120, 120, 170)
        if p.round:
            s.circle(p.pos[0], p.pos[1], p.size[0] / 2, outline=col, width=2)
        else:
            s.rect(b[0], b[1], b[2], b[3], outline=col, width=2)
        if labels and p.size[0] * p.size[1] > 0.05 and abs(p.pos[0]) < 12 and p.rests_on != "floor":
            s.text(p.pos[0], b[1] - 0.04, p.key.replace("_", " "), fill=col, anchor="mt")
    for q in L.posters():
        s.line(((-L.FACE_OUT_X - 0.03, q["y"][0]), (-L.FACE_OUT_X - 0.03, q["y"][1])), (200, 60, 60), 3)
    for x, y, d in L.ALOES:
        s.circle(x, y, d / 2, outline=PLANT, width=2)
    for x, y, d in L.LOOSE_STONES:
        s.circle(x, y, d / 2, outline=STONE, width=2)


def _draw_grid(s: Sheet, x0: int, x1: int, y0: int, y1: int) -> None:
    for x in range(x0, x1 + 1):
        if L.on_grid_x(x):
            s.line(((x, y0), (x, y1)), GRID)
            s.text(x, y0 + 0.02, f"X{x:+d}", fill=(120, 130, 150), anchor="mb")
    for y in range(y0, y1 + 1):
        if L.on_grid_y(y):
            s.line(((x0, y), (x1, y)), GRID)
            s.text(x0 + 0.05, y, f"Y{y:+d}", fill=(120, 130, 150), anchor="lm")


def plan(path: str) -> str:
    s = Sheet(-8.0, 9.5, -7.2, 7.0, 90, "Plan (front, north, at the bottom; +X = west to the right)")
    _draw_yard(s)
    _draw_grid(s, -8, 9, -7, 7)
    _draw_building_plan(s, labels=True)
    _draw_props(s, labels=True)
    for t in L.TREES:
        s.circle(t.x, t.y, t.crown_dia / 2, outline=PLANT, width=2)
        s.circle(t.x, t.y, t.trunk_dia / 2, fill=PLANT)
    for c in L.CAMERAS.values():
        if -8 < c.pos[0] < 9.5 and -7.2 < c.pos[1] < 7:
            f = c.basis()[0]
            s.circle(c.pos[0], c.pos[1], 0.08, fill=CAM, outline=CAM)
            s.arrow(c.pos[:2], (c.pos[0] + 0.9 * f[0], c.pos[1] + 0.9 * f[1]), CAM)
            s.text(c.pos[0] + 0.12, c.pos[1] + 0.12, c.name, fill=CAM, small=False)
    sx, sy = L.SUN_VECTOR[0], L.SUN_VECTOR[1]
    n = math.hypot(sx, sy)
    s.arrow((7.6 + 1.2 * sx / n, 5.6 + 1.2 * sy / n), (7.6, 5.6), SUN, 3)
    s.text(7.7, 5.9, "sunlight", fill=SUN, small=False)
    s.text(-7.9, -6.9, "dashed blue: roof sheet edges; orange: railing; dashed brown: bearers; teal: props", fill=INK)
    return s.save(path)


def site(path: str) -> str:
    s = Sheet(-18.0, 18.0, -22.0, 20.0, 34, "Site (trees, paths, cameras, sun)")
    _draw_yard(s)
    _draw_grid(s, -17, 17, -20, 18)
    _draw_building_plan(s, labels=False)
    _draw_props(s, labels=False)
    for t in L.TREES:
        s.circle(t.x, t.y, t.crown_dia / 2, outline=PLANT, width=2)
        s.circle(t.x, t.y, max(t.trunk_dia / 2, 0.1), fill=PLANT)
        s.text(t.x, t.y + 0.4, t.key, fill=PLANT, small=False, anchor="mb")
    for c in L.CAMERAS.values():
        f, r, _ = c.basis()
        half = (c.sensor_mm / 2) / c.focal_mm
        reach = 6.0
        for sgn in (-1, 1):
            d = (f[0] + sgn * half * r[0], f[1] + sgn * half * r[1])
            s.line((c.pos[:2], (c.pos[0] + reach * d[0], c.pos[1] + reach * d[1])), CAM, 1)
        s.circle(c.pos[0], c.pos[1], 0.18, fill=CAM, outline=CAM)
        s.text(c.pos[0] + 0.3, c.pos[1] - 0.3, f"{c.name} {c.focal_mm:g} mm", fill=CAM, small=False)
    sx, sy = L.SUN_VECTOR[0], L.SUN_VECTOR[1]
    n = math.hypot(sx, sy)
    s.arrow((12 + 4 * sx / n, -16 + 4 * sy / n), (12, -16), SUN, 3)
    s.text(12.3, -15.5, "sunlight (sun 28 deg up)", fill=SUN, small=False)
    for x, y, h in L.SMALL_ACACIAS:
        if -18 < x < 18 and -22 < y < 20:
            s.circle(x, y, 1.2, outline=PLANT)
    return s.save(path)


def _elevation(path: str, title: str, hfun: Callable[[Sequence[float]], float], h0: float, h1: float, front: bool) -> str:
    """Shared elevation drawing. hfun maps a world point to the horizontal axis of the sheet."""
    s = Sheet(h0, h1, -0.9, 6.3, 110, title)
    g = [(h0 + i * (h1 - h0) / 200, 0.0) for i in range(201)]
    if front:
        gz = [(h, L.ground_z(h, -4.6)) for h, _ in g]
    else:
        gz = [(h, L.ground_z(-5.4, -h)) for h, _ in g]
    s.poly(gz + [(h1, -0.9), (h0, -0.9)], fill=GROUND, outline=None)
    s.line(gz, (120, 90, 60), 2)
    pl = L.plinth()
    walls = L.wall_runs()
    wall = walls["front"] if front else walls["east"]
    half_wall = L.FACE_OUT_X if front else L.FACE_OUT_Y
    half_pl = L.PLINTH_OUT_X if front else L.PLINTH_OUT_Y
    # tower (front elevation only: it is beside the house)
    if front:
        tw = L.tank_tower()
        for m in tw["legs"] + tw["girts"] + tw["braces"]:
            if m.kind == "tower_leg" or m.a[1] < L.TOWER_CENTRE[1]:
                s.line(((m.a[0], m.a[2]), (m.b[0], m.b[2])), TIMBER, 4 if m.kind == "tower_leg" else 2)
        pr = tw["platform"]["rect"]
        s.rect(pr[0], L.TOWER_LEG_TOP_Z, pr[2], L.TOWER_PLATFORM_Z, fill=(190, 170, 140), outline=TIMBER)
        tk = tw["tank"]
        s.rect(6 - L.TANK_DIA / 2, tk["base_z"], 6 + L.TANK_DIA / 2, tk["rim_z"], fill=(86, 112, 109), outline=(47, 75, 76), width=2)
        s.poly(((6 - L.TANK_DIA / 2, tk["rim_z"]), (6, tk["lid_apex_z"]), (6 + L.TANK_DIA / 2, tk["rim_z"])), fill=(86, 112, 109), outline=(47, 75, 76))
        for z in tk["rib_z"]:
            s.line(((6 - L.TANK_DIA / 2, z), (6 + L.TANK_DIA / 2, z)), (47, 75, 76))
    # main roof
    planes = L.roof_planes()
    if front:
        mf = planes["main_front"]
        s.poly([(c[0], c[2]) for c in mf.corners], fill=(170, 178, 186), outline=ROOF, width=2)
        for col in L.sheet_columns("main_front"):
            s.line(((col.lo, L.Z_MAIN_EAVE_FRONT), (col.lo, L.Z_RIDGE_APEX)), (120, 130, 145))
        s.line(((-L.MAIN_VERGE_X, L.Z_RIDGE_CAP_TOP), (L.MAIN_VERGE_X, L.Z_RIDGE_CAP_TOP)), ROOF, 3)
    else:
        ys = [-(L.MAIN_EAVE_BACK_Y), 0.0, -(L.MAIN_EAVE_FRONT_Y)]
        tri = [(-L.MAIN_EAVE_BACK_Y, L.Z_MAIN_EAVE_BACK), (0.0, L.Z_RIDGE_APEX), (-L.MAIN_EAVE_FRONT_Y, L.Z_MAIN_EAVE_FRONT)]
        gable = [(-L.FACE_OUT_Y, L.Z_PLATE_TOP), (L.FACE_OUT_Y, L.Z_PLATE_TOP)]
        s.poly(gable + [(2.17, L.main_roof_z(2.17) - 0.058), (0.0, L.Z_RIDGE_APEX - 0.058), (-2.17, L.main_roof_z(2.17) - 0.058)],
               fill=(160, 140, 120), outline=TIMBER)
        gb = L.gables()
        db = gb["east"]["daub_band"]["z"]
        s.rect(-1.78, db[0], 1.78, db[1], fill=(205, 165, 120), outline=WALL)
        for quad in (gb["east"]["attic_openings"]["north"], gb["east"]["attic_openings"]["south"]):
            s.poly([(-q[1], q[2]) for q in quad], fill=(30, 22, 16), outline=TIMBER, width=2)
        kp = gb["king_post"]
        s.rect(kp["y"][0], kp["z0"], kp["y"][1], kp["z1"], fill=TIMBER, outline=INK)
        s.line(tri, ROOF, 4)
        s.line(((-0.2, L.Z_RIDGE_CAP_TOP - 0.05), (0, L.Z_RIDGE_CAP_TOP), (0.2, L.Z_RIDGE_CAP_TOP - 0.05)), ROOF, 3)
        del ys
    # plinth, wall, posts, openings
    s.rect(-half_pl, pl["z_base"], half_pl, pl["z_top"], fill=(200, 194, 186), outline=STONE)
    s.rect(-half_wall, wall.z_base, half_wall, wall.z_top, fill=(212, 160, 110), outline=WALL)
    sign = 1 if front else -1
    for o in wall.openings:
        a, b = sorted((sign * o.u0, sign * o.u1))
        lt = o.lintel
        la, lb = sorted((sign * lt["u0"], sign * lt["u1"]))
        s.rect(la, lt["z0"], lb, lt["z1"], fill=TIMBER, outline=INK)
        s.rect(a, o.sill_z, b, o.head_z, fill=(40, 30, 24), outline=TIMBER, width=2)
        s.text((a + b) / 2, (o.sill_z + o.head_z) / 2, o.id, fill=(240, 230, 210), small=False, anchor="mm")
    for u0, u1 in wall.post_spans:
        a, b = sorted((sign * u0, sign * u1))
        s.rect(a, L.Z_FLOOR, b, L.Z_BRICK_TOP, fill=TIMBER, outline=INK)
    s.rect(-half_wall, L.Z_BRICK_TOP, half_wall, L.Z_PLATE_TOP, fill=(125, 95, 65), outline=INK)
    if not front:
        for q in L.posters():
            s.rect(-q["y"][1], q["z"][0], -q["y"][0], q["z"][1], fill=(214, 203, 178), outline=(150, 60, 50))
    sl = L.sun_line_on_front_wall()
    if front:
        s.line(((-half_wall, sl), (half_wall, sl)), SUN, 2, dash=0.12)
        s.text(half_wall + 0.05, sl, f"sun line {sl:+.2f}", fill=SUN, anchor="lm")
    # deck, stumps, bearers
    posts = [p for p in L.veranda_posts() if (abs(p.y - L.VERANDA_POST_LINE_Y) < 1e-6 if front else abs(p.x - L.VERANDA_POST_LINE_X) < 1e-6)]
    for st in L.stumps():
        on_line = abs(st.y - L.VERANDA_POST_LINE_Y) < 1e-6 if front else abs(st.x - L.VERANDA_POST_LINE_X) < 1e-6
        if on_line:
            h = hfun((st.x, st.y, 0))
            s.rect(h - st.size / 2, st.z_base, h + st.size / 2, st.z_top, fill=(150, 125, 100) if st.kind == "log" else (165, 158, 150), outline=INK)
            s.rect(h - L.SEC_BEARER[0] / 2, L.Z_STUMP_TOP, h + L.SEC_BEARER[0] / 2, L.Z_BEARER_TOP, fill=TIMBER, outline=INK)
    if front:
        e0, e1 = L.DECK_EDGE_EAST_X, L.DECK_EDGE_WEST_X
    else:
        e0, e1 = -L.DECK_EDGE_SOUTH_Y, -L.DECK_EDGE_FRONT_Y
    s.rect(e0 + 0.03, L.Z_BEARER_TOP, e1 - 0.03, L.Z_DECK_JOIST_TOP, fill=(150, 120, 90), outline=INK)
    s.rect(e0, L.Z_DECK_JOIST_TOP, e1, L.Z_DECK, fill=(190, 165, 130), outline=INK)
    # stairs
    st = L.stairs()
    if front:
        for z, nose, back in st["treads"]:
            s.rect(st["x"][0], z - st["tread_thickness"], st["x"][1], z, fill=(190, 170, 140), outline=INK)
        for m in st["stringers"]:
            s.rect(m.a[0] - 0.025, 0.0, m.a[0] + 0.025, 0.62, outline=TIMBER)
    else:
        for z, nose, back in st["treads"]:
            s.rect(-back, z - st["tread_thickness"], -nose, z, fill=(190, 170, 140), outline=INK)
        m = st["stringers"][0]
        s.line(((-m.a[1], m.a[2]), (-m.b[1], m.b[2])), TIMBER, 3)
        for bs in st["back_steps"]:
            c = bs["centre"]
            w = bs.get("dia", bs.get("size", (0.5,))[1] if "size" in bs else 0.45)
            s.rect(-c[1] - w / 2, 0.0, -c[1] + w / 2, bs["top_z"], fill=(165, 158, 150), outline=INK)
    # posts, beam, railing
    for p in posts:
        h = hfun((p.x, p.y, 0))
        half = (p.sx if front else p.sy) / 2
        s.rect(h - half, L.Z_DECK, h + half, p.z_top, fill=(160, 140, 115), outline=INK)
        if p.name != "newel":
            s.text(h, -0.12, p.name, anchor="mt", small=False)
    beam = next(m for m in L.veranda_beams() if m.name == ("beam_front" if front else "beam_east"))
    s.rect(hfun(beam.a), L.Z_BEAM_SOFFIT, hfun(beam.b), L.Z_BEAM_TOP, fill=(135, 110, 85), outline=INK)
    for m in L.veranda_beams():
        if m.kind == "knee_brace" and (abs(m.a[1] - m.b[1]) < 1e-6) == front:
            s.line(((hfun(m.a), m.a[2]), (hfun(m.b), m.b[2])), TIMBER, 3)
    for b in L.rail_bays():
        along_front = abs(b.a[1] - b.b[1]) < 1e-6
        if along_front != front or b.name == "R5":
            continue
        a, c = sorted((hfun((b.a[0], b.a[1], 0)), hfun((b.b[0], b.b[1], 0))))
        s.rect(a, b.top_z - 0.05, c, b.top_z, fill=RAIL, outline=INK)
        s.rect(a, b.bottom_rail_soffit_z, c, b.bottom_rail_soffit_z + 0.075, fill=RAIL, outline=INK)
        for i in range(1, b.balusters + 1):
            if i in b.missing:
                continue
            h = a + i * b.pitch
            s.rect(h - 0.019, b.bottom_rail_soffit_z + 0.075, h + 0.019, b.top_z - 0.05, fill=(215, 150, 80), outline=None)
        s.text((a + c) / 2, 1.28, b.name, fill=INK, anchor="mm")
    # lean-to roofs
    if front:
        fl = planes["front_leanto"]
        s.poly([(c[0], c[2]) for c in fl.corners], fill=(178, 150, 130), outline=ROOF, width=2)
        for col in L.sheet_columns("front_leanto"):
            s.line(((col.lo, L.Z_LEANTO_EAVE), (col.lo, min(L.LEANTO_Z_AT_WALL, L.front_leanto_z(min(-L.FACE_OUT_Y, col.lo + 1.0))))), (130, 110, 100))
        s.line(((L.HIP_TOP[0], L.HIP_TOP[2]), (L.HIP_FOOT[0], L.HIP_FOOT[2])), ROOF, 3)
        dp = L.dish_and_panel()["dish"]
        s.line(((dp["foot"][0], dp["foot"][2]), (dp["centre"][0], dp["centre"][2])), INK, 3)
        s.circle(dp["centre"][0], dp["centre"][2], L.DISH_DIA / 2, outline=PROP, width=2)
    else:
        el = planes["east_leanto"]
        s.poly([(-c[1], c[2]) for c in el.corners], fill=(178, 150, 130), outline=ROOF, width=2)
        for col in L.sheet_columns("east_leanto"):
            s.line(((-col.hi, L.Z_LEANTO_EAVE), (-col.hi, min(L.LEANTO_Z_AT_WALL, L.east_leanto_z(min(-L.FACE_OUT_X, -col.hi - 1.0))))), (130, 110, 100))
        s.line(((-L.HIP_TOP[1], L.HIP_TOP[2]), (-L.HIP_FOOT[1], L.HIP_FOOT[2])), ROOF, 3)
        fz = [(-y, L.front_leanto_z(y)) for y in (-L.FACE_OUT_Y, L.FRONT_LEANTO_EAVE_Y)]
        s.line(fz, ROOF, 2, dash=0.1)
    # props that stand in this elevation's foreground
    for p in L.props():
        if p.rests_on not in ("ground", "deck") or p.leaning:
            continue
        near_front = front and p.pos[1] < -2.2
        near_east = (not front) and p.pos[0] < -3.2
        if near_front or near_east:
            h = hfun(p.pos)
            w = (p.aabb()[2] - p.aabb()[0]) if front else (p.aabb()[3] - p.aabb()[1])
            s.rect(h - w / 2, p.pos[2], h + w / 2, p.pos[2] + p.size[2], outline=PROP)
    # level marks on the right
    marks = (("ground", 0.0), ("deck", L.Z_DECK), ("rail", L.Z_RAIL_TOP), ("beam soffit", L.Z_BEAM_SOFFIT),
             ("lean-to eave", L.Z_LEANTO_EAVE), ("plate top", L.Z_PLATE_TOP), ("main eave", L.Z_MAIN_EAVE_FRONT),
             ("ridge cap", L.Z_RIDGE_CAP_TOP))
    label_z = -1.0
    for name, z in sorted(marks, key=lambda m: m[1]):
        label_z = max(z, label_z + 0.15)      # keep labels of close levels legible
        s.line(((h1 - 1.62, z), (h1 - 1.52, z)), INK, 2)
        s.line(((h1 - 1.52, z), (h1 - 1.42, label_z)), INK, 1)
        s.text(h1 - 1.4, label_z, f"{z:+.2f} {name}", anchor="lm")
    for m in range(math.ceil(h0), math.floor(h1) + 1):
        ok = L.on_grid_x(m) if front else L.on_grid_y(-m)
        if ok:
            s.line(((m, -0.9), (m, -0.6)), GRID, 2)
            s.text(m, -0.62, (f"X{m:+d}" if front else f"Y{-m:+d}"), fill=(120, 130, 150), anchor="mb")
    return s.save(path)


def front(path: str) -> str:
    return _elevation(path, "Front (north) elevation, looking +Y", lambda p: p[0], -7.0, 9.6, True)


def east(path: str) -> str:
    return _elevation(path, "East (gable) elevation, looking +X; the front is on the right", lambda p: -p[1], -4.6, 7.4, False)


def write_plots(out_dir: str) -> List[str]:
    """Write all drawings into out_dir and return their paths."""
    os.makedirs(out_dir, exist_ok=True)
    return [plan(os.path.join(out_dir, "layout_plan.png")), front(os.path.join(out_dir, "layout_front.png")),
            east(os.path.join(out_dir, "layout_east.png")), site(os.path.join(out_dir, "layout_site.png"))]


if __name__ == "__main__":
    for written in write_plots(sys.argv[1] if len(sys.argv) > 1 else "."):
        print("wrote", written)
