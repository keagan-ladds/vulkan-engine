"""Detailed walls of the homestead: plinth, floor, mud-brick walls with earth render, lintels, W6, daub band.

Owner "walls" in layout.py's table. ``build(scene=None)`` replaces the grey proxies of
blockout.build_walls() and returns the objects it made (collection ``hs_walls``):

    hs_walls_plinth_core      mud-mortar body of the stone plinth and its rammed-earth fill (-0.2..+0.8)
    hs_walls_plinth_stones    ~250 individual fieldstones, roughly coursed, biggest at the corners
    hs_walls_floor            interior earth floor, top +0.80, polished dark by feet near the door
    hs_walls_<run>            the four walls (front, back, east, west): the displaced outer render shell
                              with the openings, post recesses, lintel rebates and the 20 mm recess of W6
                              cut, hand-formed rounded returns into the openings, wavy faces
    hs_walls_<run>_inside     the interior face and inner returns of the same solid (bump only; the two
                              objects share their boundary vertices, so together they are closed)
    hs_walls_lintel_<id>_*    two 100 x 150 timbers over every opening, and an inner plank (not over W6)
    hs_walls_daub_band        earth daub on the feet of the east gable boards (+3.70..+4.00)

HOW THE SURFACE IS MADE
    Each wall has one displaced outer material and one bump-mapped interior material. The outer
    material layers brick -> scratch coat -> finish coat -> repair coat (ART_DIRECTION 3.2) and stains
    them (water, splash, soot, hand polish, contact dirt). What goes where is not noise: three
    "story" images per wall are painted procedurally in numpy at 2.5 mm per pixel in wall
    coordinates (u along the wall, z up; the returns of the openings are unfolded into the opening
    area) from the rules of the art bible: loss to brick at the foot, the sill ends, the door jambs,
    the hero patch in bay A, 40 % of the back wall; delamination plates; cracks beside every post,
    along the lintels and out of the opening corners; rain rills on the back wall; soot above D1.
    The brickwork itself (courses of layout.BRICK_COURSE, 300 mm bricks with varied length, eroded
    arrises, per-brick tone, cupped faces on the weather wall, the newer W6 infill) is painted into
    the same images, so it holds up in the close-ups (S4a) without a brick scan.
    Heights (metres, outward): finish coat 0, scratch coat -8 mm, brick face -20 mm, joints -32 mm.
    A per-vertex attribute ``fade`` brings the displacement to 0 where the outer material meets the
    interior one (and at the wall top and the gable ends), so the displaced shell never tears.

All randomness is seeded from the wall name; a re-run gives the same building.
"""

import math
import os
import sys
import zlib

import bpy
import bmesh  # noqa: E402  (bmesh needs bpy imported first)
import numpy as np
from mathutils import Matrix, Vector, noise as mnoise

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as hs  # noqa: E402
import layout as L  # noqa: E402

COLLECTION = "hs_walls"
PREFIX = "hs_walls_"
MASK_UV = "MaskUV"                 # per-wall UV map in 0..1 over the story images

# ------------------------------------------------------------------------------------------ geometry
CELL_M = 0.10                      # max size of the base-mesh cells on the wall faces
ROUND_R = 0.032                    # radius of the hand-formed render returns into the openings
ROUND_ROWS = (0.25, 0.55, 1.0)     # extra vertex rows (fractions of ROUND_R) beside every rounded edge
REVEAL_OUT_W = 0.15                # reveal depth (from the outer face) still dressed as outside render
FADE_FULL_W = 0.06                 # displacement at full strength up to this depth (the window frames)
WARP_XY_M = 0.0065                 # hand-built waviness of the faces (out of plane), metres
WARP_Z_M = 0.0035                  # same, vertical
WARP_SCALE_M = 0.75                # size of the bulges
PLANK_T = 0.05                     # thickness of the lintel's inner plank (layout lintel["inner_plank"][1])

# ------------------------------------------------------------------------------------------ story images
PX_M = 0.0025                      # story-image resolution: 2.5 mm per pixel
IMG_PAD_U = 0.40                   # image margin beyond the wall ends (unfolded end faces)
IMG_PAD_Z = 0.05

# Albedo targets (ART_DIRECTION 3.1 table and 3.2 / 3.3), sRGB hex
# The art bible's albedo table (3.1) gives the render as #b5814f, but its final-frame target for the
# sunlit render (#d49a62, 3.2) is reached at the project grade with a darker, more saturated albedo
# (PIPELINE_NOTES 2.1 exposure table); these values are tuned to that target, not to the table.
FINISH = "#9c6e38"
SCRATCH = "#77604a"
SLIP = "#c9a877"
REPAIR = "#96693f"
DAMP = "#7c5536"
BRICK = "#74553a"
BRICK_NEW = "#7c5636"
MORTAR = "#9a6e4a"
DUST = "#a46e45"
SOOT = "#2e2a27"
INNER = "#a8875f"
LIMEWASH = "#7fa39a"
SOOT_BROWN = "#4f3a2a"
FLOOR = "#8a6848"
STONE = "#7f756c"
STONE_IRON = "#9a7050"
LICHEN = "#b4b79a"
ALGAE = "#3c3d2b"
TIMBER_SHELTERED = "#7d5a3c"

# How each side weathers (ART_DIRECTION 3.1 rule 5 and 3.2). Shares are of the rendered face area.
STORY = {
    "front": dict(loss_bias=0.0, loss_share=None, delam_share=0.15, mapcrack=0.35, foot_band=0.6, cove=0.0,
                  splash=0.30, damp=0.15, rills=0, crack_w=1.0, cup=0.0, joint=0.0, slip=0.15, top_streaks=0.25),
    "east": dict(loss_bias=0.03, loss_share=None, delam_share=0.15, mapcrack=0.5, foot_band=0.6, cove=0.0,
                 splash=0.35, damp=0.2, rills=0, crack_w=1.0, cup=0.0, joint=0.0, slip=0.15, top_streaks=0.25),
    "back": dict(loss_bias=0.0, loss_share=0.40, delam_share=0.25, mapcrack=0.6, foot_band=0.0, cove=1.0,
                 splash=0.85, damp=0.9, rills=28, crack_w=1.2, cup=0.45, joint=0.55, slip=0.0, top_streaks=0.9),
    "west": dict(loss_bias=0.06, loss_share=None, delam_share=0.30, mapcrack=1.0, foot_band=0.0, cove=1.0,
                 splash=0.6, damp=0.35, rills=0, crack_w=1.7, cup=0.12, joint=0.15, slip=0.0, top_streaks=0.45),
}


def _seed(*parts) -> int:
    return zlib.crc32("|".join(str(p) for p in parts).encode()) & 0x7FFFFFFF


def _lin(hexstr):
    """sRGB hex -> linear RGBA tuple."""
    h = hexstr.lstrip("#")
    c = [int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4)]
    return tuple(v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4 for v in c) + (1.0,)


def _tint(role, target_hex):
    """Per-channel multiplier that brings the texture set's mean albedo to ``target_hex``."""
    _, _, entry = hs.find_asset(role)
    mean = _lin("#%02x%02x%02x" % tuple(entry["diffuse_mean_srgb"]))
    tgt = _lin(target_hex)
    return tuple(t / max(m, 1e-4) for t, m in zip(tgt[:3], mean[:3]))


def _rough_scale(role, target):
    """Roughness multiplier that brings the set's mean roughness to ``target``."""
    _, _, entry = hs.find_asset(role)
    return target / max(entry.get("roughness_mean", 0.8), 0.05)


# =============================================================================================
# numpy painting kit (all in wall metres; arrays are rows = z (bottom first), columns = u)
# =============================================================================================
def _ss(x, a, b):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _vnoise(h, w, cell_y, cell_x, rng):
    """Value noise with cells of ``cell_y`` x ``cell_x`` pixels, smooth-interpolated, 0..1."""
    gh, gw = int(h / cell_y) + 3, int(w / cell_x) + 3
    lat = rng.random((gh, gw), dtype=np.float32)
    ys = np.arange(h, dtype=np.float32) / cell_y + rng.random()
    xs = np.arange(w, dtype=np.float32) / cell_x + rng.random()
    y0, x0 = ys.astype(np.int32), xs.astype(np.int32)
    fy, fx = ys - y0, xs - x0
    fy, fx = fy * fy * (3 - 2 * fy), fx * fx * (3 - 2 * fx)
    r0, r1 = lat[y0], lat[y0 + 1]
    a = r0[:, x0] * (1 - fx) + r0[:, x0 + 1] * fx
    b = r1[:, x0] * (1 - fx) + r1[:, x0 + 1] * fx
    return a * (1 - fy)[:, None] + b * fy[:, None]


def _fbm(h, w, cell_m, rng, octaves=5, gain=0.5, aniso=1.0):
    """Fractal noise, standardised (mean 0, std 1). ``aniso`` > 1 stretches it vertically."""
    out = np.zeros((h, w), np.float32)
    amp, cell = 1.0, cell_m / PX_M
    for _ in range(octaves):
        if cell < 1.5:
            break
        out += amp * (_vnoise(h, w, cell * aniso, cell, rng) - 0.5)
        amp *= gain
        cell *= 0.5
    return (out - out.mean()) / (out.std() + 1e-6)


def _blur(a, r):
    """Box blur of radius ``r`` pixels (separable, cumulative sums)."""
    r = int(max(1, r))
    out = a.astype(np.float32)
    for axis in (0, 1):
        c = np.cumsum(np.pad(out, [(r + 1, r) if i == axis else (0, 0) for i in range(2)], mode="edge"),
                      axis=axis, dtype=np.float64)
        if axis == 0:
            out = ((c[2 * r + 1:] - c[:-2 * r - 1]) / (2 * r + 1)).astype(np.float32)
        else:
            out = ((c[:, 2 * r + 1:] - c[:, :-2 * r - 1]) / (2 * r + 1)).astype(np.float32)
    return out


def _dilate(a, r):
    out = a.copy()
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            if dx * dx + dy * dy <= r * r:
                out = np.maximum(out, np.roll(np.roll(a, dy, 0), dx, 1))
    return out


class Canvas:
    """Pixel grid of one wall's story images and the wall coordinates of every pixel."""

    def __init__(self, u_lo, u_hi, z_lo, z_hi):
        self.u0, self.z0 = u_lo - IMG_PAD_U, z_lo - IMG_PAD_Z
        self.w = int(math.ceil((u_hi + IMG_PAD_U - self.u0) / PX_M))
        self.h = int(math.ceil((z_hi + IMG_PAD_Z - self.z0) / PX_M))
        self.U = (self.u0 + (np.arange(self.w, dtype=np.float32) + 0.5) * PX_M)[None, :]
        self.Z = (self.z0 + (np.arange(self.h, dtype=np.float32) + 0.5) * PX_M)[:, None]
        self.size = (self.w * PX_M, self.h * PX_M)

    def uv(self, u, z):
        return ((u - self.u0) / self.size[0], (z - self.z0) / self.size[1])

    def zeros(self):
        return np.zeros((self.h, self.w), np.float32)

    def stamp(self, arr, pts, widths, soft=0.5):
        """Draw a polyline sampled densely (``pts`` N x 2 in metres) with per-point ``widths`` (metres)."""
        if len(pts) == 0:
            return
        px = (pts[:, 0] - self.u0) / PX_M - 0.5
        py = (pts[:, 1] - self.z0) / PX_M - 0.5
        r = np.asarray(widths, np.float32) / (2 * PX_M)
        reach = int(math.ceil(float(r.max()) + 1.5))
        bx, by = np.round(px).astype(np.int32), np.round(py).astype(np.int32)
        for dy in range(-reach, reach + 1):
            for dx in range(-reach, reach + 1):
                ix, iy = bx + dx, by + dy
                ok = (ix >= 0) & (iy >= 0) & (ix < self.w) & (iy < self.h)
                d = np.hypot(ix - px, iy - py)
                val = np.clip((r + soft - d) / (2 * soft), 0.0, 1.0)
                np.maximum.at(arr, (iy[ok], ix[ok]), val[ok])


def _crack_path(rng, start, angle_deg, length, wander_deg=14.0, step=0.003, pull=0.25):
    """Random-walk polyline from ``start`` heading ``angle_deg`` (0 = +u, 90 = +z)."""
    n = max(2, int(length / step))
    a0 = math.radians(angle_deg)
    a = a0
    p = np.array(start, np.float64)
    pts = np.empty((n, 2))
    for i in range(n):
        a += math.radians(rng.normal(0.0, wander_deg)) - pull * (a - a0)
        p = p + step * np.array((math.cos(a), math.sin(a)))
        pts[i] = p
    return pts


def _draw_crack(cv, arr, rng, start, angle, length, width, branches=1):
    pts = _crack_path(rng, start, angle, length)
    t = np.linspace(0.0, 1.0, len(pts))
    widths = width * (1.0 - 0.75 * t) * (0.75 + 0.5 * rng.random(len(pts)) ** 3)
    cv.stamp(arr, pts, widths)
    for _ in range(branches):
        if rng.random() < 0.7 and len(pts) > 20:
            k = int(rng.uniform(0.2, 0.7) * len(pts))
            side = rng.choice((-1, 1))
            _draw_crack(cv, arr, rng, pts[k], angle + side * rng.uniform(25, 55),
                        length * rng.uniform(0.2, 0.45), width * 0.6, branches=0)


def _stepped_crack(cv, arr, rng, start, end, width, course, run_z0):
    """Crack that steps up through the bed and head joints from ``start`` to ``end``."""
    pts = []
    u, z = start
    sgn = 1.0 if end[0] > u else -1.0
    while z < end[1]:
        z_next = min(end[1], run_z0 + (math.floor((z - run_z0) / course) + 1) * course)
        for zz in np.arange(z, z_next, 0.003):
            pts.append((u + rng.normal(0, 0.0015), zz))
        du = sgn * rng.uniform(0.10, 0.17)
        for uu in np.arange(0.0, abs(du), 0.003):
            pts.append((u + sgn * uu, z_next + rng.normal(0, 0.0015)))
        u, z = u + du, z_next
    pts = np.array(pts)
    cv.stamp(arr, pts, width * (0.7 + 0.6 * rng.random(len(pts))))


# =============================================================================================
# the story images of one wall
# =============================================================================================
def _bricks(cv, run, rng, st, infill_rect):
    """Brick height (1 = face, 0 = joint root) and per-brick tone, painted over the whole canvas."""
    h, w = cv.h, cv.w
    course = L.BRICK_COURSE
    wob_z = 0.0035 * _fbm(h, w, 0.6, rng, octaves=3)
    wob_u = 0.003 * _fbm(h, w, 0.3, rng, octaves=3)
    pits = _fbm(h, w, 0.02, rng, octaves=3)
    erosion = _fbm(h, w, 0.12, rng, octaves=4)
    height = np.zeros((h, w), np.float32)
    tone = np.zeros((h, w), np.float32)

    def lay(region, zz, uu, z0, arris, joint_lo, tones_bias, cup, jmul=1.0):
        c_lo = int(math.floor((cv.z0 - z0) / course)) - 1
        c_hi = int(math.ceil((cv.z0 + cv.size[1] - z0) / course)) + 1
        for ci in range(c_lo, c_hi + 1):
            zlo = z0 + ci * course - 0.02
            r0 = max(0, int((zlo - cv.z0) / PX_M))
            r1 = min(h, int((zlo + course + 0.04 - cv.z0) / PX_M) + 1)
            if r1 <= r0:
                continue
            zb_, ub_ = zz[r0:r1], uu[r0:r1]
            sel = (np.floor((zb_ - z0) / course) == ci) & region[r0:r1]
            if not sel.any():
                continue
            jz = rng.uniform(0.010, 0.018) * jmul
            fz = (zb_ - z0) - ci * course
            dz = np.minimum(fz - jz / 2, course - jz / 2 - fz)
            start = cv.u0 - rng.uniform(0.0, 0.31) - (0.155 if ci % 2 else 0.0)
            bounds = [start]
            while bounds[-1] < cv.u0 + cv.size[0] + 0.4:
                bounds.append(bounds[-1] + rng.uniform(0.285, 0.335))
            bounds = np.array(bounds)
            jw = rng.uniform(0.010, 0.022, len(bounds)) * jmul
            boff = rng.normal(0.0, 0.07, len(bounds))
            tones = np.clip(rng.normal(0.5, 0.16, len(bounds)) + tones_bias, 0, 1)
            outl = rng.random(len(bounds)) < 0.1
            tones[outl] = rng.choice((0.05, 0.95), outl.sum())
            ar = arris * rng.uniform(0.6, 1.5, len(bounds))
            idx = np.clip(np.searchsorted(bounds, ub_) - 1, 0, len(bounds) - 2)
            du = np.minimum(ub_ - bounds[idx] - jw[idx] / 2, bounds[idx + 1] - jw[idx + 1] / 2 - ub_)
            d = np.minimum(du, dz) + 0.004 * erosion[r0:r1]
            prof = _ss(d, -0.002, ar[idx])
            face = 1.0 - cup * np.clip(d / 0.05, 0.0, 1.0) - 0.22 * np.clip(pits[r0:r1] - 0.3, 0, None)
            hh = joint_lo + (1.0 - joint_lo) * prof * (face + boff[idx]) - 0.12 * erosion[r0:r1]
            height[r0:r1][sel] = hh[sel]
            tone[r0:r1][sel] = tones[idx][sel]

    zz = np.broadcast_to(cv.Z, (h, w)) + wob_z
    uu = np.broadcast_to(cv.U, (h, w)) + wob_u
    every = np.ones((h, w), bool)
    lay(every, zz, uu, run.z_base, 0.016, st["joint"], 0.0, st["cup"])
    if infill_rect is not None:          # W6: newer, sharper, redder brick in its own courses
        u0, u1, z0, z1 = infill_rect
        inside = (cv.U >= u0 - 0.002) & (cv.U <= u1 + 0.002) & (cv.Z >= z0 - 0.002) & (cv.Z <= z1 + 0.002)
        lay(np.broadcast_to(inside, (h, w)), zz - 0.4 * wob_z, uu, z0 + 0.004, 0.008, 0.0, 0.2, 0.0, jmul=1.5)
    return np.clip(height, 0, 1), tone


def _rect_dist(cv, u0, u1, z0, z1):
    du = np.maximum(np.maximum(u0 - cv.U, cv.U - u1), 0.0)
    dz = np.maximum(np.maximum(z0 - cv.Z, cv.Z - z1), 0.0)
    return np.hypot(du, dz)


def _paint_story(run):
    """Paint the three RGBA story images of one wall; returns (canvas, [A, B, C] channel lists)."""
    st = STORY[run.name]
    rng = np.random.default_rng(_seed("walls", run.name))
    long = run.axis == "x"
    u_lo, u_hi = (-L.FACE_OUT_X, L.FACE_OUT_X) if long else (-L.FACE_IN_Y, L.FACE_IN_Y)
    cv = Canvas(u_lo, u_hi, run.z_base, run.z_top)
    U, Z = cv.U, cv.Z
    zb, zt = run.z_base, run.z_top
    h, w = cv.h, cv.w
    openings = [o for o in run.openings if not o.bricked_up]
    infill = next(((o.u0, o.u1, o.sill_z, o.head_z) for o in run.openings if o.bricked_up), None)

    holes = np.zeros((h, w), bool)
    for o in openings:
        holes |= (U > o.u0) & (U < o.u1) & (Z > o.sill_z) & (Z < o.head_z)
    face = ~holes & (U > u_lo) & (U < u_hi)

    # ---- loss to brick ------------------------------------------------------------------------
    F = np.full((h, w), st["loss_bias"], np.float32)
    if st["foot_band"]:
        F += st["foot_band"] * np.clip(1.0 - (Z - zb) / 0.25, 0, 1) ** 1.5
    for a, b in run.post_spans:
        d = np.maximum(np.maximum(a - U, U - b), 0.0)
        F += 0.22 * np.clip(1.0 - d / 0.06, 0, 1)
    for o in openings:
        for cu, cz in ((o.u0, o.head_z), (o.u1, o.head_z)) + (((o.u0, o.sill_z), (o.u1, o.sill_z)) if o.kind != "door" else ()):
            F += 0.30 * np.clip(1.0 - np.hypot(U - cu, Z - cz) / 0.22, 0, 1)
        F += 0.12 * np.clip(1.0 - _rect_dist(cv, o.u0, o.u1, o.sill_z, o.head_z) / 0.05, 0, 1)
        if o.kind == "window":           # tongues under both ends of the sill, where the water runs off
            for su, s in ((o.u0, 1.0), (o.u1, -1.0)):
                below = o.sill_z - Z
                tongue_len = rng.uniform(0.30, 0.50)
                F += 0.75 * np.clip(1.0 - np.abs(U - su - s * 0.02) / 0.075, 0, 1) * \
                    np.clip(1.0 - below / tongue_len, 0, 1) * (below > -0.01)
        else:                            # door jambs 0.6..1.4 above the floor, from carried loads
            for jamb, s in ((o.u0, 1.0), (o.u1, -1.0)):
                along = np.clip(1.0 - np.maximum(np.abs(Z - (zb + 1.0)) - 0.4, 0) / 0.08, 0, 1)
                across = np.clip(1.0 - np.maximum(-s * (U - jamb), 0) / 0.12, 0, 1) * ((s * (U - jamb)) < 0.36)
                F += 0.75 * along * across
    if run.name == "front":              # the hero patch in bay A (ragged ~1.1 x 1.4, nine or ten courses)
        F += 1.2 * np.clip(1.0 - np.hypot((U + 2.47) / 0.50, (Z - 1.72) / 0.72), 0, 1) ** 0.6
    if run.name == "back":               # worst in the bottom metre and below W5
        F += 0.35 * np.clip(1.0 - (Z - zb) / 1.0, 0, 1)
        for o in openings:
            F += 0.35 * np.clip(1.0 - np.maximum(np.abs(U - (o.u0 + o.u1) / 2) - 0.2, 0) / 0.35, 0, 1) * (Z < o.sill_z)
    if st["cove"]:
        F += 1.5 * (Z < zb + 0.16 + 0.08 * _fbm(h, w, 0.25, rng, 3))
    n_loss = _fbm(h, w, 0.45, rng, octaves=7, gain=0.55)
    field = F + 0.22 * n_loss
    if st["loss_share"]:
        thr = float(np.quantile(field[face], 1.0 - st["loss_share"]))
    else:
        thr = 0.62
    loss = _ss(field, thr - 0.012, thr + 0.012)

    # ---- repair coat (front: around W2 and the foot of bay A, ~12 %) -----------------------------
    repair = np.zeros((h, w), np.float32)
    if run.name == "front":
        n_rep = _fbm(h, w, 0.25, rng, octaves=5)
        w2 = next(o for o in openings if o.id == "W2")
        rf = 1.0 - _rect_dist(cv, w2.u0 - 0.02, w2.u1 + 0.02, w2.sill_z - 0.12, w2.head_z) / 0.2
        rf = np.maximum(rf, 1.0 - _rect_dist(cv, -2.95, -1.15, zb, zb + 0.22) / 0.25)
        repair = _ss(rf + 0.18 * n_rep, 0.45, 0.47)
        loss *= 1.0 - repair

    # ---- delamination of the finish coat (8 mm step to the scratch coat) ---------------------------
    plates = _fbm(h, w, 0.32, rng, octaves=6, gain=0.5)
    rim = _blur(loss, 0.12 / PX_M)
    dfield = plates + 2.2 * rim + 0.6 * np.clip(1.0 - (Z - zb) / 0.5, 0, 1)
    keep = face & (loss < 0.5) & (repair < 0.5)
    dthr = float(np.quantile(dfield[keep], 1.0 - st["delam_share"])) if keep.any() else 9.0
    delam = _ss(dfield, dthr - 0.03, dthr + 0.03) * (1.0 - repair)

    # ---- cracks (0.5 = none, 0 = open crack, >0.5 = lifted edge) ------------------------------------
    core = cv.zeros()
    cw = 0.0032 * st["crack_w"]
    for a, b in run.post_spans:          # earth shrinks away from the posts
        for edge, s in ((a, -1.0), (b, 1.0)):
            if not (u_lo - 0.01 < edge < u_hi + 0.01):
                continue
            z = zb + rng.uniform(0.0, 0.2)
            while z < zt - 0.1:
                seg = rng.uniform(0.3, 1.1)
                pts = _crack_path(rng, (edge + s * rng.uniform(0.006, 0.025), z), 90.0, seg, wander_deg=6, pull=0.4)
                cv.stamp(core, pts, cw * (0.6 + 0.8 * rng.random(len(pts)) ** 2))
                z += seg + rng.uniform(0.0, 0.25)
    for o in run.openings:
        lt = o.lintel
        for zz in (lt["z0"], lt["z1"]):  # along the lintel's edges
            pts = _crack_path(rng, (lt["u0"] - 0.01, zz + rng.normal(0, 0.004)), 0.0, lt["u1"] - lt["u0"] + 0.02,
                              wander_deg=4, pull=0.5)
            cv.stamp(core, pts, cw * 0.8 * (0.5 + rng.random(len(pts))))
        if o.bricked_up:
            continue
        for cu, s in ((lt["u0"], -1.0), (lt["u1"], 1.0)):       # up and out of the head corners
            ang = 90.0 - s * rng.uniform(25.0, 50.0)
            _draw_crack(cv, core, rng, (cu, lt["z1"]), ang, rng.uniform(0.4, 0.9), cw * rng.uniform(0.9, 1.6))
        if o.kind == "window":                                 # down and out of the sill corners
            for cu, s in ((o.u0, -1.0), (o.u1, 1.0)):
                ang = -90.0 + s * rng.uniform(20.0, 45.0)
                _draw_crack(cv, core, rng, (cu, o.sill_z), ang, rng.uniform(0.35, 0.8), cw * rng.uniform(0.8, 1.4))
    for _ in range(int(3 + 4 * st["crack_w"])):                # random shrinkage cracks
        _draw_crack(cv, core, rng, (rng.uniform(u_lo + 0.2, u_hi - 0.2), rng.uniform(zb + 0.3, zt - 0.3)),
                    rng.choice((60.0, 90.0, 120.0, -70.0)) + rng.normal(0, 15), rng.uniform(0.2, 0.6),
                    cw * 0.7, branches=2)
    if run.name == "back":               # stepped settlement crack, W5 top-east corner to the plate
        w5 = next(o for o in openings if o.id == "W5")
        _stepped_crack(cv, core, rng, (w5.lintel["u0"], w5.lintel["z1"]), (w5.lintel["u0"] - 0.45, zt), cw * 1.4,
                       L.BRICK_COURSE, zb)
    core *= (1.0 - loss) * (1.0 - repair)
    broken = _ss(_fbm(h, w, 0.08, rng, octaves=3), -0.2, 0.6)        # lifted edges come and go
    ring = (_dilate((delam > 0.5).astype(np.float32), 2) - (delam > 0.5)) * (1.0 - loss)
    lift = 0.3 * ring * (1.0 + st["crack_w"]) / 2.7 * broken
    rills = cv.zeros()
    for _ in range(st["rills"]):         # rain rills on the weather wall, from below the plate
        u = rng.uniform(u_lo + 0.1, u_hi - 0.1)
        z0 = zt - rng.uniform(0.05, 0.35)
        ln = rng.uniform(0.3, 1.5)
        pts = _crack_path(rng, (u, z0), -90.0, ln, wander_deg=3, pull=0.6)
        t = np.linspace(0, 1, len(pts))
        cv.stamp(rills, pts, rng.uniform(0.010, 0.030) * (1.0 - 0.6 * t), soft=3.0)
    crackv = np.clip(0.5 - 0.5 * core + 0.25 * lift - 0.45 * rills, 0, 1)

    # split bricks in the hero patch: cracks through the brick itself
    if run.name == "front":
        for cu, cz in ((-2.62, 1.43), (-2.21, 1.89)):
            pts = _crack_path(rng, (cu, cz - 0.05), 85.0, 0.1, wander_deg=8)
            cv.stamp(core, pts, 0.003)
        crackv = np.minimum(crackv, 0.5 - 0.5 * core)

    # ---- bricks ---------------------------------------------------------------------------------
    brick_h, tone = _bricks(cv, run, rng, st, infill)

    # ---- water: streaks under the sills and from the wall top, damp base ----------------------------
    streak_n = np.clip(0.5 + 0.5 * _fbm(h, w, 0.012, rng, octaves=3, aniso=40.0), 0, 1)
    water = st["damp"] * _ss(-(Z - zb) + 0.06 * _fbm(h, w, 0.2, rng, 3), -0.35, -0.02)
    for o in openings:
        if o.kind != "window":
            continue
        for su in (o.u0 + 0.03, o.u1 - 0.03, (o.u0 + o.u1) / 2):
            below = o.sill_z - Z
            water = np.maximum(water, 0.75 * np.exp(-((U - su) / 0.06) ** 2) * (below > 0) *
                               np.clip(1.0 - below / 1.1, 0, 1) * streak_n)
    top = np.clip(1.0 - (zt - Z) / (0.5 + 0.8 * st["top_streaks"]), 0, 1)
    water = np.maximum(water, st["top_streaks"] * top * _ss(streak_n, 0.45, 0.8))
    water = np.maximum(water, rills * 0.9)

    # ---- soot: plume above D1, fainter above W1 and W5; charcoal tally marks and drawing --------------
    soot = cv.zeros()
    for o in openings:
        k = {"D1": 1.0, "W1": 0.35, "W5": 0.45}.get(o.id, 0.0)
        if not k:
            continue
        cu = (o.u0 + o.u1) / 2
        up = Z - o.head_z
        spread = 0.18 + 0.9 * np.clip(up, 0, None) + (o.u1 - o.u0) * 0.35
        plume = np.clip(1.0 - np.abs(U - cu) / spread, 0, 1) * np.clip(1.0 - up / 0.55, 0, 1) * (up > -0.02)
        soot = np.maximum(soot, k * plume * np.clip(0.75 + 0.35 * _fbm(h, w, 0.15, rng, 4), 0, 1))
    if run.name == "front":
        marks = cv.zeros()
        for gi in range(3):              # tally marks in groups of five
            u = -1.86 + gi * 0.085
            for j in range(4 if gi < 2 else 3):
                x = u + j * 0.014 + rng.normal(0, 0.002)
                pts = _crack_path(rng, (x, 1.52), 88 + rng.normal(0, 3), 0.07, wander_deg=2)
                cv.stamp(marks, pts, 0.0035)
            if gi < 2:
                pts = _crack_path(rng, (u - 0.006, 1.535), 28.0, 0.075, wander_deg=2)
                cv.stamp(marks, pts, 0.0035)
        # a child's house and figure
        for a, b in (((-1.60, 1.42), (-1.47, 1.42)), ((-1.60, 1.42), (-1.60, 1.53)), ((-1.47, 1.42), (-1.47, 1.53)),
                     ((-1.62, 1.52), (-1.535, 1.60)), ((-1.535, 1.60), (-1.45, 1.52)), ((-1.40, 1.42), (-1.38, 1.47)),
                     ((-1.36, 1.42), (-1.38, 1.47)), ((-1.38, 1.47), (-1.38, 1.53)), ((-1.41, 1.51), (-1.35, 1.51))):
            n = 30
            pts = np.linspace(a, b, n) + rng.normal(0, 0.0012, (n, 2))
            cv.stamp(marks, pts, 0.004)
        cv.stamp(marks, np.array([(-1.38 + 0.014 * math.cos(t), 1.548 + 0.016 * math.sin(t))
                                  for t in np.linspace(0, 6.3, 40)]), 0.0035)
        soot = np.maximum(soot, 0.9 * marks * (1.0 - loss))

    # ---- hand polish: east jamb of D1 at +1.9..+2.2 --------------------------------------------------
    polish = cv.zeros()
    for o in openings:
        if o.kind == "door":
            polish = np.clip(1.0 - np.hypot((U - o.u0) / 0.14, (Z - 2.05) / 0.17), 0, 1) ** 0.7

    # ---- W6 infill and the mortar smeared over the render round it -------------------------------
    infill_m = cv.zeros()
    if infill is not None:
        u0, u1, z0, z1 = infill
        d = _rect_dist(cv, u0, u1, z0, z1)
        inside = (U > u0) & (U < u1) & (Z > z0) & (Z < z1)
        smear = np.clip(1.0 - d / (0.025 + 0.02 * np.clip(_fbm(h, w, 0.05, rng, 3), 0, None)), 0, 1) * 0.45
        infill_m = np.where(inside, 1.0, smear)
        loss = np.where(inside, 1.0, loss)
        delam = np.where(inside, 0.0, delam)

    # ---- splash and dust at the foot, cove erosion -------------------------------------------------
    splash = st["splash"] * _ss(-(Z - zb) + 0.07 * _fbm(h, w, 0.12, rng, 5), -0.32, -0.04)
    cove = cv.zeros()
    if st["cove"]:
        cove = np.clip(1.0 - (Z - zb) / 0.3, 0, 1) ** 1.6 * np.clip(0.7 + 0.35 * _fbm(h, w, 0.2, rng, 4), 0, 1.2)

    imgs = ([loss, delam, crackv, brick_h], [tone, np.clip(water, 0, 1), np.clip(soot, 0, 1), repair],
            [polish, infill_m, np.clip(splash, 0, 1), np.clip(cove, 0, 1)])
    return cv, imgs


def _image(name, chans):
    old = bpy.data.images.get(name)
    if old is not None:
        bpy.data.images.remove(old)
    h, w = chans[0].shape
    img = bpy.data.images.new(name, w, h, alpha=True, float_buffer=False)
    img.colorspace_settings.name = "Non-Color"
    img.alpha_mode = "CHANNEL_PACKED"
    img.pixels.foreach_set(np.ascontiguousarray(np.stack(chans, axis=-1), dtype=np.float32).ravel())
    img.update()
    try:
        img.pack()
    except RuntimeError:
        pass
    return img


# =============================================================================================
# wall geometry
# =============================================================================================
def _lines(breaks, lo, hi, step):
    vals = sorted({round(min(max(b, lo), hi), 5) for b in list(breaks) + [lo, hi]})
    out = [vals[0]]
    for a, b in zip(vals, vals[1:]):
        n = max(1, int(math.ceil((b - a) / step - 1e-9)))
        out += [a + (b - a) * i / n for i in range(1, n + 1)]
    res = [out[0]]
    for v in out[1:]:
        if v - res[-1] > 0.0008:
            res.append(v)
        else:
            res[-1] = v if v in vals else res[-1]
    return res


def _w_samples():
    T, R = L.WALL_T, ROUND_R
    s = {0.0, T, L.RENDER_T, 0.15, 0.2, FADE_FULL_W, 0.10, REVEAL_OUT_W, 0.25}
    s |= {R * k for k in ROUND_ROWS} | {T - R * k for k in ROUND_ROWS}
    return sorted(round(v, 5) for v in s)


class WallGeo:
    """Base mesh of one wall in wall coordinates (u along, z up, w inward from the outer face)."""

    def __init__(self, run):
        self.run = run
        self.T = L.WALL_T
        self.long = run.axis == "x"
        self.u_lo, self.u_hi = (-L.FACE_OUT_X, L.FACE_OUT_X) if self.long else (-L.FACE_IN_Y, L.FACE_IN_Y)
        self.inward = 1.0 if run.face_in > run.face_out else -1.0
        self.holes = [o for o in run.openings if not o.bricked_up]
        ub, zb = [], []
        for a, b in run.post_spans:
            ub += [a, b]
        for o in run.openings:
            lt = o.lintel
            ub += [o.u0, o.u1, lt["u0"], lt["u1"]]
            zb += [o.sill_z, o.head_z, lt["z0"], lt["z1"], lt["z0"] + PLANK_T]
            if not o.bricked_up:
                for e in (o.u0, o.u1):
                    ub += [e + s * ROUND_R * k for s in (-1, 1) for k in ROUND_ROWS]
                if o.sill_z > run.z_base + 1e-6:
                    zb += [o.sill_z + s * ROUND_R * k for s in (-1, 1) for k in ROUND_ROWS]
        self.us = _lines(ub, self.u_lo, self.u_hi, CELL_M)
        self.zs = _lines(zb, run.z_base, run.z_top, CELL_M)
        self.W = _w_samples()
        nu, nz = len(self.us) - 1, len(self.zs) - 1
        self.depth = [[self._classify(0.5 * (self.us[i] + self.us[i + 1]), 0.5 * (self.zs[j] + self.zs[j + 1]))
                       for j in range(nz)] for i in range(nu)]
        # rounded edges: (point a, point b, normal toward the solid) in (u, z)
        self.segments = []
        for o in self.holes:
            self.segments.append(((o.u0, o.sill_z), (o.u0, o.head_z), (-1.0, 0.0)))
            self.segments.append(((o.u1, o.sill_z), (o.u1, o.head_z), (1.0, 0.0)))
            if o.sill_z > run.z_base + 1e-6:
                self.segments.append(((o.u0, o.sill_z), (o.u1, o.sill_z), (0.0, -1.0)))

    def _classify(self, u, z):
        """Front depth of the solid at a cell (0 = render face), or None where there is no wall."""
        wf = 0.0
        for o in self.run.openings:
            lt = o.lintel
            if lt["u0"] < u < lt["u1"]:
                if lt["inner_plank"] and lt["z0"] < z < lt["z0"] + PLANK_T:
                    return None                   # lintel timbers and the inner plank fill the whole depth
                if lt["z0"] < z < lt["z1"]:
                    wf = max(wf, lt["depth_from_outer_face"])
            if o.u0 < u < o.u1 and o.sill_z < z < o.head_z:
                return L.RENDER_T if o.bricked_up else None
        for a, b in self.run.post_spans:
            if a < u < b:
                wf = max(wf, L.SEC_WALL_POST[0])
        return wf

    def world(self, u, z, w):
        if self.long:
            return Vector((u, self.run.face_out + self.inward * w, z))
        return Vector((self.run.face_out + self.inward * w, u, z))

    def world_dir(self, du, dz, dw):
        if self.long:
            return Vector((du, self.inward * dw, dz))
        return Vector((self.inward * dw, du, dz))

    def round_point(self, u, z, w):
        """Move a vertex onto the quarter-circle return of the nearest rounded opening edge."""
        R, T = ROUND_R, self.T
        best = None
        for (a, b, n) in self.segments:
            ax, ay, bx, by = a[0], a[1], b[0], b[1]
            vx, vy = bx - ax, by - ay
            t = max(0.0, min(1.0, ((u - ax) * vx + (z - ay) * vy) / (vx * vx + vy * vy)))
            qx, qy = ax + t * vx, ay + t * vy
            dx, dy = u - qx, z - qy
            d = math.hypot(dx, dy)
            if d > 1e-7 and dx * n[0] + dy * n[1] < -1e-7:
                continue
            if best is None or d < best[0] - 1e-7:
                best = [d, (qx, qy), [n]]
            elif abs(d - best[0]) <= 1e-7:
                best[2].append(n)
        if best is None:
            return u, z, w
        d, q, normals = best
        out = []
        for t, back in ((w, False), (T - w, True)):
            face = t < 1e-6 and d < R - 1e-7
            reveal = d < 1e-6 and -1e-6 < t < R - 1e-7
            if not (face or reveal):
                continue
            phi = (R - d) / (2 * R) * (math.pi / 2) if face else (R + t) / (2 * R) * (math.pi / 2)
            d2, t2 = R - R * math.sin(phi), R - R * math.cos(phi)
            if d > 1e-6:
                dirx, diry = (u - q[0]) / d, (z - q[1]) / d
            else:
                dirx, diry = sum(n[0] for n in normals), sum(n[1] for n in normals)
                ln = math.hypot(dirx, diry)
                dirx, diry = dirx / ln, diry / ln
            out = (q[0] + dirx * d2, q[1] + diry * d2, T - t2 if back else t2)
        return out if out else (u, z, w)

    def fade(self, u, z, w):
        f = min(1.0, max(0.0, (REVEAL_OUT_W - w) / (REVEAL_OUT_W - FADE_FULL_W)))
        f *= min(1.0, max(0.0, (self.run.z_top - z) / 0.12))
        if not self.long:
            f *= min(1.0, max(0.0, (self.u_hi - abs(u)) / 0.1))
        return f

    def build(self, name, canvas, collection):
        us, zs, W, T = self.us, self.zs, self.W, self.T
        nu, nz = len(us) - 1, len(zs) - 1
        keys, params, faces = {}, [], []

        def vid(i, j, w):
            k = (i, j, int(round(w * 1e5)))
            if k not in keys:
                keys[k] = len(params)
                params.append((us[i], zs[j], w))
            return keys[k]

        def strip(i_or_j, along, lo, hi, normal, axis):
            """Faces on the line ``i_or_j`` (u line if axis 'u', z line if 'z') across one cell edge."""
            ws = [v for v in W if lo - 1e-7 <= v <= hi + 1e-7]
            for wa, wb in zip(ws, ws[1:]):
                if axis == "u":
                    quad = [vid(i_or_j, along, wa), vid(i_or_j, along + 1, wa), vid(i_or_j, along + 1, wb), vid(i_or_j, along, wb)]
                else:
                    quad = [vid(along, i_or_j, wa), vid(along + 1, i_or_j, wa), vid(along + 1, i_or_j, wb), vid(along, i_or_j, wb)]
                faces.append((quad, 0 if wa < REVEAL_OUT_W - 1e-6 else 1, normal, axis))

        inf = float("inf")
        dep = lambda i, j: inf if self.depth[i][j] is None else self.depth[i][j]
        for i in range(nu):
            for j in range(nz):
                wf = self.depth[i][j]
                if wf is None:
                    continue
                faces.append(([vid(i, j, wf), vid(i + 1, j, wf), vid(i + 1, j + 1, wf), vid(i, j + 1, wf)], 0, (0, 0, -1), "w"))
                faces.append(([vid(i, j, T), vid(i + 1, j, T), vid(i + 1, j + 1, T), vid(i, j + 1, T)], 1, (0, 0, 1), "w"))
        for i in range(nu + 1):                 # u lines
            for j in range(nz):
                a = dep(i - 1, j) if i > 0 else inf
                b = dep(i, j) if i < nu else inf
                if i in (0, nu) and not self.long:
                    continue
                if a == b or min(a, b) >= T:
                    continue
                strip(i, j, min(a, b), min(max(a, b), T), (1 if a < b else -1, 0, 0), "u")
        for j in range(nz + 1):                 # z lines
            for i in range(nu):
                a = dep(i, j - 1) if j > 0 else inf
                b = dep(i, j) if j < nz else inf
                if j == 0:
                    continue                    # the wall stands on the plinth
                if j == nz:
                    if a < T:
                        ws = [v for v in W if v >= a - 1e-7]
                        for wa, wb in zip(ws, ws[1:]):
                            faces.append(([vid(i, j, wa), vid(i + 1, j, wa), vid(i + 1, j, wb), vid(i, j, wb)], 1, (0, 1, 0), "z"))
                    continue
                if a == b or min(a, b) >= T:
                    continue
                strip(j, i, min(a, b), min(max(a, b), T), (0, 1 if a < b else -1, 0), "z")

        # rounding, warping, world positions
        rounded = [self.round_point(*p) for p in params]
        bm = bmesh.new()
        uvl = bm.loops.layers.uv.new(MASK_UV)
        fade = []
        verts = []
        for (u, z, w), p in zip(rounded, params):
            pos = self.world(u, z, w)
            n = mnoise.noise_vector(pos / WARP_SCALE_M) + 0.45 * mnoise.noise_vector(pos / (WARP_SCALE_M * 0.33) + Vector((7.1, 3.3, 1.9)))
            kz = min(1.0, max(0.0, (z - self.run.z_base) / 0.3)) * min(1.0, max(0.0, (self.run.z_top - z) / 0.2))
            pos += Vector((n.x * WARP_XY_M * kz, n.y * WARP_XY_M * kz, n.z * WARP_Z_M * kz))
            verts.append(bm.verts.new(pos))
            fade.append(self.fade(*p))
        bm.verts.ensure_lookup_table()
        for quad, mat, nrm, axis in faces:
            if len(set(quad)) < 4:
                continue
            vs = [verts[k] for k in quad]
            want = self.world_dir(nrm[0], nrm[1], nrm[2])
            e1 = vs[2].co - vs[0].co
            e2 = vs[3].co - vs[1].co
            if e1.cross(e2).dot(want) < 0:
                vs.reverse()
                quad = list(reversed(quad))
            try:
                f = bm.faces.new(vs)
            except ValueError:
                continue
            f.material_index = mat
            f.smooth = True
            for loop, k in zip(f.loops, quad):
                u, z, w = params[k]
                if axis == "u":
                    u = u + nrm[0] * w if nrm[0] else u
                elif axis == "z":
                    z = z + nrm[1] * w if nrm[1] else z
                loop[uvl].uv = canvas.uv(u, z)
        obj = hs.object_from_bmesh(name, bm, collection=collection)
        obj.data.attributes.new("fade", "FLOAT", "POINT").data.foreach_set("value", fade)
        hs.shade_smooth_by_angle(obj, 50.0)
        return obj


# =============================================================================================
# materials
# =============================================================================================
def _img_node(g, img, uv):
    n = g.node("ShaderNodeTexImage", image=img, interpolation="Linear", extension="EXTEND")
    g.link(uv, n.inputs["Vector"])
    sep = g.node("ShaderNodeSeparateColor")
    g.link(n.outputs["Color"], sep.inputs["Color"])
    return sep.outputs["Red"], sep.outputs["Green"], sep.outputs["Blue"], n.outputs["Alpha"]


def _scale_col(g, col, factor):
    return g.vmath("SCALE", col, scale=factor)


def _mul_col(g, col, rgb):
    return g.mix(1.0, col, tuple(rgb) + (1.0,) if len(rgb) == 3 else rgb, "RGBA", blend="MULTIPLY")


def _ratio(a_hex, b_hex):
    a, b = _lin(a_hex), _lin(b_hex)
    return tuple(x / max(y, 1e-4) for x, y in zip(a[:3], b[:3]))


def _noise(g, scale_m, seed, detail=4.0):
    """Fractal noise 0..1 over world position, ``scale_m`` the size of its largest features."""
    n = g.node("ShaderNodeTexNoise", noise_dimensions="4D")
    g.link(g.node("ShaderNodeNewGeometry").outputs["Position"], n.inputs["Vector"])
    n.inputs["W"].default_value = float(seed) * 3.7
    n.inputs["Scale"].default_value = 1.0 / scale_m
    n.inputs["Detail"].default_value = float(detail)
    return n.outputs["Fac"]


def _position(g):
    return g.separate_xyz(g.node("ShaderNodeNewGeometry").outputs["Position"])


SCRATCH_SET = "excavated_soil_wall"
BRICK_FACE_SET = "ground.mud_cracked_dry"   # coarse earth for the scratch coat (an alternate of walls.earth_render)


def _outer_material(run, imgs):
    st = STORY[run.name]
    seed = _seed("mat", run.name) % 97
    mat, g = hs.new_material(PREFIX + "render_" + run.name)
    uv = g.node("ShaderNodeUVMap", uv_map=MASK_UV).outputs["UV"]
    loss, delam, crackv, brick_h = _img_node(g, imgs[0], uv)
    tone, water, soot, repair = _img_node(g, imgs[1], uv)
    polish, infill, splash, cove = _img_node(g, imgs[2], uv)
    fade = hs.mask_attribute(g, "fade")
    _, _, pz = _position(g)

    # brick: hand-painted courses carrying the crazed clay of the brick scan
    # crazed clay on the brick faces (ART_DIRECTION 3.3: polygons of 40..80 mm); the manifest's
    # walls.mud_brick scan is a wall of blocks whose own outlines fight the painted courses
    bt = hs.pbr_layer(g, BRICK_FACE_SET, displaced=True, displacement_scale=0.1, tile_scale=0.4, seed=seed,
                      tint=_tint(BRICK_FACE_SET, BRICK), roughness_scale=_rough_scale(BRICK_FACE_SET, 0.95))
    tone_f = g.map_range(tone, 0.0, 1.0, 0.66, 1.3)
    bcol = _scale_col(g, bt.color, tone_f)
    bcol = g.mix(g.map_range(tone, 0.6, 1.0, 0.0, 0.35), bcol, _mul_col(g, bt.color, _ratio("#8a5a3c", BRICK)), "RGBA")
    joint = g.map_range(brick_h, 0.08, 0.5, 1.0, 0.0, interpolation="SMOOTHSTEP")
    bcol = g.mix(g.math("MULTIPLY", joint, 0.9), bcol, _mul_col(g, bt.color, _ratio(MORTAR, BRICK)), "RGBA")
    new = g.map_range(infill, 0.6, 0.9, 0.0, 1.0)
    bcol = g.mix(new, bcol, _scale_col(g, _mul_col(g, bt.color, _ratio(BRICK_NEW, BRICK)), tone_f), "RGBA")
    bh = g.math("MULTIPLY_ADD", brick_h, 0.012, -0.032)
    bh = g.math("ADD", bh, bt.height)
    bh = g.math("MULTIPLY_ADD", new, 0.020, bh)
    brick = hs.Layer(color=bcol, roughness=bt.roughness, ao=bt.ao, height=bh, name="brick")

    scratch = hs.pbr_layer(g, SCRATCH_SET, displaced=True, displacement_scale=0.07, tile_scale=0.6,
                           tint=_tint(SCRATCH_SET, SCRATCH), seed=seed, roughness_scale=_rough_scale(SCRATCH_SET, 0.95))
    scratch.height = g.math("ADD", scratch.height, -0.008)
    finish = hs.detiled_layer(g, "walls.earth_render", displaced=True, displacement_scale=0.8,
                              tint=_tint("walls.earth_render", FINISH), macro_value=0.10, seed=seed,
                              roughness_scale=_rough_scale("walls.earth_render", 0.85))
    # a hand-applied coat: tonal mottling at two scales, redder and yellower batches, sand grain
    mot = g.math("ADD", _noise(g, 0.5, seed + 1), g.math("MULTIPLY", _noise(g, 0.09, seed + 2), 0.6))
    finish.color = _scale_col(g, finish.color, g.map_range(mot, 0.55, 1.05, 0.74, 1.18))
    batch = g.map_range(_noise(g, 0.8, seed + 4), 0.4, 0.65, 0.0, 0.6)
    finish.color = g.mix(batch, finish.color, _mul_col(g, finish.color, (1.04, 0.9, 0.8)), "RGBA")
    finish.height = g.math("MULTIPLY_ADD", _noise(g, 0.0018, seed + 5, detail=2.0), 0.0011, finish.height)
    grains = g.map_range(_noise(g, 0.003, seed + 8, detail=1.0), 0.3, 0.7, 0.86, 1.12)          # sand, grit, chaff
    finish.color = _scale_col(g, finish.color, grains)
    dirt = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.35, threshold=0.55, softness=0.18, distortion=0.4, seed=seed + 9),
                  0.55)
    finish.color = g.mix(dirt, finish.color, _mul_col(g, finish.color, (0.84, 0.78, 0.74)), "RGBA")
    scratch.height = g.math("MULTIPLY_ADD", _noise(g, 0.003, seed + 6, detail=1.0), 0.0012, scratch.height)
    scratch.color = _scale_col(g, scratch.color, g.map_range(_noise(g, 0.2, seed + 7), 0.3, 0.7, 0.8, 1.12))
    if st["slip"]:
        slip_m = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.7, threshold=0.62, softness=0.12, seed=seed + 3),
                        g.map_range(pz, 1.5, 2.1, 0.0, 1.0))
        finish.color = g.mix(g.math("MULTIPLY", slip_m, 0.7), finish.color,
                             _mul_col(g, finish.color, _ratio(SLIP, FINISH)), "RGBA")
        finish.roughness = g.mix(slip_m, finish.roughness, 0.75, "FLOAT")
    # repair coat: the same hand-applied earth in a redder batch, smoother (trowelled flatter), no map cracks
    rep = hs.Layer(color=_mul_col(g, finish.color, _ratio(REPAIR, FINISH)), roughness=0.8, ao=finish.ao,
                   height=g.math("MULTIPLY_ADD", finish.height, 0.6, 0.0015), name="repair")

    coat = g.math("SUBTRACT", 1.0, loss, clamp=True)
    s = hs.mix_layers(g, brick, scratch, coat)
    s = hs.mix_layers(g, s, finish, g.math("MULTIPLY", coat, g.math("SUBTRACT", 1.0, delam, clamp=True)))
    s = hs.mix_layers(g, s, rep, repair)

    # map cracking of the finish coat (cells 60..150 mm, cracks ~1 mm)
    geo = g.node("ShaderNodeNewGeometry").outputs["Position"]
    warp = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(geo, warp.inputs["Vector"])
    warp.inputs["Scale"].default_value = 6.0
    warp.inputs["Detail"].default_value = 3.0
    wv = g.vmath("ADD", geo, g.vmath("SCALE", g.vmath("SUBTRACT", warp.outputs["Color"], (0.5, 0.5, 0.5)), scale=0.1))
    vor = g.node("ShaderNodeTexVoronoi", voronoi_dimensions="3D", feature="DISTANCE_TO_EDGE")
    g.link(wv, vor.inputs["Vector"])
    vor.inputs["Scale"].default_value = 1.0 / 0.095
    mc = g.map_range(vor.outputs["Distance"], 0.0, 0.009, 1.0, 0.0, interpolation="SMOOTHSTEP")
    mc = g.math("MULTIPLY", mc, g.map_range(_noise(g, 0.05, seed + 12), 0.42, 0.6, 0.0, 1.0))   # hairlines break off
    mc_where = hs.mask_noise(g, scale_m=0.9, threshold=0.62 - 0.17 * st["mapcrack"], softness=0.15, seed=seed + 11)
    on_finish = g.math("MULTIPLY", coat, g.math("SUBTRACT", 1.0, g.math("MAXIMUM", delam, repair), clamp=True))
    mc = g.math("MULTIPLY", mc, g.math("MULTIPLY", mc_where, on_finish))
    # cracks, rills and lifted edges from the story image
    crack_h = g.math("MULTIPLY", g.math("SUBTRACT", crackv, 0.5), 0.009)
    s.height = g.math("ADD", g.math("ADD", s.height, crack_h), g.math("MULTIPLY", mc, -0.001))
    dark = g.math("MAXIMUM", g.map_range(crackv, 0.42, 0.18, 0.0, 1.0), g.math("MULTIPLY", mc, 0.45))
    col = _scale_col(g, s.color, g.math("MULTIPLY_ADD", dark, -0.6, 1.0))
    rough = s.roughness

    # stains (colour and roughness only)
    col = g.mix(g.math("MULTIPLY", water, 0.6), col, _mul_col(g, col, _ratio(DAMP, FINISH)), "RGBA")
    rough = g.mix(water, rough, 0.9, "FLOAT")
    col = g.mix(g.math("MULTIPLY", splash, 0.8), col, _mul_col(g, finish.color, _ratio(DUST, FINISH)), "RGBA")
    col = g.mix(g.math("MULTIPLY", soot, 0.92), col, _lin(SOOT), "RGBA")
    col = g.mix(polish, col, _scale_col(g, col, 0.62), "RGBA")
    rough = g.mix(polish, rough, 0.55, "FLOAT")
    smear = g.math("MULTIPLY", g.map_range(infill, 0.15, 0.45, 0.0, 1.0), g.map_range(infill, 0.55, 0.7, 1.0, 0.0))
    col = g.mix(smear, col, _mul_col(g, bt.color, _ratio(MORTAR, BRICK)), "RGBA")
    contact = hs.mask_levels(g, hs.mask_ao(g, distance_m=0.18, samples=6), 0.35, 0.85)
    col = g.mix(g.math("MULTIPLY", contact, 0.5), col, _scale_col(g, col, 0.5), "RGBA")

    height = g.math("MULTIPLY_ADD", cove, -0.025, s.height)
    height = g.math("MULTIPLY", height, fade)
    out = hs.Layer(color=col, roughness=rough, ao=s.ao, height=height, name="wall")
    hs.finish_material(mat, g, out, displacement="both", ao_strength=0.4)
    return mat


def _inner_material():
    name = PREFIX + "render_inside"
    if name in bpy.data.materials:
        return bpy.data.materials[name]
    mat, g = hs.new_material(name)
    base = hs.detiled_layer(g, "walls.earth_render", tint=_tint("walls.earth_render", INNER), macro_value=0.12,
                            roughness_scale=_rough_scale("walls.earth_render", 0.85), seed=5)
    _, _, pz = _position(g)
    edge = g.math("ADD", pz, g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.25, threshold=0.5, softness=0.5, seed=21), 0.08))
    lime = g.math("MULTIPLY", g.map_range(edge, L.Z_FLOOR + 1.47, L.Z_FLOOR + 1.53, 1.0, 0.0),
                  hs.mask_noise(g, scale_m=0.35, threshold=0.35, softness=0.08, seed=22))
    col = g.mix(g.math("MULTIPLY", lime, 0.8), base.color, _mul_col(g, base.color, _ratio(LIMEWASH, INNER)), "RGBA")
    rough = g.mix(lime, base.roughness, 0.8, "FLOAT")
    smoke = g.map_range(pz, L.Z_FLOOR + 1.6, L.Z_BRICK_TOP, 0.0, 0.8)
    col = g.mix(smoke, col, _lin(SOOT_BROWN), "RGBA")
    col = g.mix(g.map_range(pz, L.Z_FLOOR + 0.15, L.Z_FLOOR, 0.0, 0.5), col, _scale_col(g, col, 0.55), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rough, ao=base.ao, height=base.height,
                                        normal=base.normal), displacement="bump", ao_strength=0.5)
    return mat


# =============================================================================================
# plinth, floor, lintels, daub band
# =============================================================================================
def _stone_material():
    mat, g = hs.new_material(PREFIX + "plinth_stone")
    rock = hs.pbr_layer(g, "ground.rock", space="object", blend=0.2, tint=_tint("ground.rock", STONE),
                        roughness_scale=_rough_scale("ground.rock", 0.8))
    rnd = hs.mask_attribute(g, "stone_rand")
    col = _scale_col(g, rock.color, g.map_range(rnd, 0.0, 1.0, 0.8, 1.2))
    iron = g.map_range(g.math("FRACT", g.math("MULTIPLY", rnd, 7.31)), 0.68, 0.72, 0.0, 0.7)
    col = g.mix(iron, col, _mul_col(g, rock.color, _ratio(STONE_IRON, STONE)), "RGBA")
    px, py, pz = _position(g)
    nrm = g.separate_xyz(g.node("ShaderNodeNewGeometry").outputs["Normal"])
    up_or_south = g.math("MAXIMUM", g.map_range(nrm[2], 0.4, 0.8), g.map_range(nrm[1], 0.5, 0.85))
    lichen = g.math("MULTIPLY", up_or_south, hs.mask_noise(g, scale_m=0.035, threshold=0.66, softness=0.02, seed=31))
    col = g.mix(lichen, col, _lin(LICHEN), "RGBA")
    crev = hs.mask_levels(g, hs.mask_ao(g, distance_m=0.06, samples=6), 0.25, 0.8)
    col = g.mix(g.math("MULTIPLY", crev, 0.7), col, _lin(DUST), "RGBA")
    low = g.map_range(g.math("ADD", pz, g.math("MULTIPLY", hs.mask_noise(g, 0.15, 0.5, 0.5, seed=33), 0.12)),
                      0.45, 0.1, 0.0, 0.5)
    col = g.mix(low, col, _mul_col(g, col, _ratio("#8a6448", STONE)), "RGBA")
    algae = g.math("MULTIPLY", g.map_range(py, 2.0, 2.15), g.map_range(pz, 0.35, 0.1, 0.0, 0.7))
    col = g.mix(algae, col, _lin(ALGAE), "RGBA")
    glint = hs.mask_noise(g, scale_m=0.012, threshold=0.8, softness=0.02, seed=34)
    rough = g.mix(glint, g.mix(lichen, rock.roughness, 0.92, "FLOAT"), 0.38, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rough, ao=rock.ao, height=rock.height, normal=rock.normal),
                       displacement="bump", ao_strength=0.6)
    return mat


def _mortar_material():
    mat, g = hs.new_material(PREFIX + "plinth_mortar")
    m = hs.pbr_layer(g, "ground.dirt_red", tile_scale=0.6, tint=_tint("ground.dirt_red", "#8c6648"),
                     roughness_scale=_rough_scale("ground.dirt_red", 0.95))
    px, py, pz = _position(g)
    col = g.mix(g.map_range(pz, 0.45, 0.0, 0.0, 0.6), m.color, _mul_col(g, m.color, _ratio("#8e5634", MORTAR)), "RGBA")
    col = g.mix(g.math("MULTIPLY", g.map_range(py, 2.0, 2.15), g.map_range(pz, 0.35, 0.1, 0.0, 0.6)), col,
                _lin(ALGAE), "RGBA")
    crev = hs.mask_levels(g, hs.mask_ao(g, distance_m=0.05, samples=6), 0.2, 0.9)
    col = g.mix(g.math("MULTIPLY", crev, 0.6), col, _scale_col(g, col, 0.45), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=m.roughness, ao=m.ao, height=m.height, normal=m.normal),
                       displacement="bump", ao_strength=0.6, bump_strength=0.6)
    return mat


def _stone(bm, rnd_layer, rng, centre, size, out_axis, out_sign, value):
    """One fieldstone: a boxy superellipsoid, knocked about by noise and cut by a few flat fracture
    planes (angular, sub-rounded), its flattest face turned outward."""
    sx, sy, sz = size
    ret = bmesh.ops.create_icosphere(bm, subdivisions=3, radius=1.0)
    off = Vector(rng.uniform(-50, 50, 3))
    rot = Matrix.Rotation(rng.normal(0, 0.05), 3, "Z") @ Matrix.Rotation(rng.normal(0, 0.04), 3, "X") @ \
        Matrix.Rotation(rng.normal(0, 0.04), 3, "Y")
    e = rng.uniform(0.18, 0.38)
    half = Vector((sx / 2, sy / 2, sz / 2))
    planes = []
    for _ in range(int(rng.integers(3, 7))):
        n = Vector(rng.normal(0, 1, 3)).normalized()
        if abs(n[out_axis]) > 0.8:
            continue
        reach = sum(abs(n[i]) * half[i] for i in range(3))
        planes.append((n, reach * rng.uniform(0.72, 0.92)))
    for v in ret["verts"]:
        n = v.co.copy()
        p = Vector([math.copysign(abs(c) ** e, c) for c in n])
        p = Vector((p.x * half.x, p.y * half.y, p.z * half.z))
        p += n * (mnoise.fractal(p * 6.0 + off, 0.6, 2.0, 4) * 0.014 + mnoise.noise(p * 25.0 + off) * 0.0035)
        for pn, d in planes:
            k = p.dot(pn) - d
            if k > 0:
                p -= pn * (k * 0.92)
        o = p[out_axis] * out_sign
        lim = size[out_axis] / 2 * 0.9
        if o > lim:
            p[out_axis] = out_sign * (lim + (o - lim) * 0.3)
        v.co = rot @ p + Vector(centre)
        v[rnd_layer] = value


def _build_plinth(coll):
    """Mud-mortar core (also the rammed-earth fill) and the coursed fieldstones of its outer face."""
    pl = L.plinth()
    x0, y0, x1, y1 = pl["outer"]
    zb, zt = pl["z_base"], pl["z_top"]
    rng = np.random.default_rng(_seed("plinth"))
    smin, smax = pl["stone_size"]
    recess = 0.022
    core = hs.make_box(PREFIX + "plinth_core", (x1 - x0 - 2 * recess, y1 - y0 - 2 * recess, zt - zb - 0.003),
                       anchor=(0, 0, -1), bevel=0.02, max_edge_m=0.3, warp=0.006, seed=3, collection=coll)
    core.location = ((x0 + x1) / 2, (y0 + y1) / 2, zb)
    core.data.materials.append(_mortar_material())

    bm = bmesh.new()
    rl = bm.verts.layers.float.new("stone_rand")
    heights, z = [], zb
    while zt - z > 0.36:
        hgt = rng.uniform(0.2, 0.32)
        heights.append((z, hgt))
        z += hgt
    heights.append((z, zt - z))
    sides = (("x", y0, 1, -1.0, x0, x1), ("x", y1, 1, 1.0, x0, x1),
             ("y", x0, 0, -1.0, y0, y1), ("y", x1, 0, 1.0, y0, y1))
    ring = L.PLINTH_T
    count = 0

    def put(ax, fixed, out_axis, sgn, along0, along1, z0, z1, dep, proud):
        nonlocal count
        ln, hz = along1 - along0, z1 - z0
        c_out = fixed + sgn * (proud - dep / 2)
        centre = ((along0 + along1) / 2, c_out, (z0 + z1) / 2)
        size = (ln * 1.04, dep, hz * 1.04)
        if ax == "y":
            centre, size = (c_out, centre[0], centre[2]), (dep, size[0], size[2])
        _stone(bm, rl, rng, centre, size, out_axis, sgn, float(rng.random()))
        count += 1

    for ci, (cz, ch) in enumerate(heights):
        top_course = ci == len(heights) - 1
        for si, (ax, fixed, out_axis, sgn, lo, hi) in enumerate(sides):
            owns = (si < 2) == (ci % 2 == 0)          # which pair of sides carries the corner stones
            a = lo if owns else lo + ring
            b = hi if owns else hi - ring
            pos = a
            first = True
            while pos < b - 0.04:
                near = min(pos - lo, hi - pos)
                ln = rng.uniform(0.3, smax) if near < 0.6 else rng.uniform(smin, smax)
                if first and owns:
                    ln = rng.uniform(0.4, 0.46)
                ln = min(ln, b - pos)
                if b - (pos + ln) < smin * 0.6:
                    ln = b - pos
                joint = rng.uniform(0.008, 0.02)
                at_corner = owns and (pos - lo < 0.05 or hi - (pos + ln) < 0.05)
                dep = ring if at_corner else rng.uniform(0.2, 0.32)
                proud = rng.uniform(0.0, 0.016)
                frac = 1.0 if top_course else rng.uniform(0.7, 1.0)
                z0 = cz + 0.006
                z1 = cz + ch * frac - 0.008
                if top_course:
                    z1 = zt - 0.006
                put(ax, fixed, out_axis, sgn, pos + joint / 2, pos + ln - joint / 2, z0, z1, dep, proud)
                if not top_course and frac < 0.86:      # pinning stone in the gap above a short stone
                    put(ax, fixed, out_axis, sgn, pos + joint / 2 + rng.uniform(0, 0.05), pos + ln - joint / 2 - rng.uniform(0, 0.05),
                        z1 + 0.01, cz + ch - 0.008, rng.uniform(0.12, 0.2), proud * 0.5)
                pos += ln
                first = False
    stones = hs.object_from_bmesh(PREFIX + "plinth_stones", bm, collection=coll, smooth_angle_deg=55.0)
    stones.data.materials.append(_stone_material())
    return [core, stones]


def _build_floor(coll):
    pl = L.plinth()
    fx0, fy0, fx1, fy1 = pl["floor_rect"]
    mat, g = hs.new_material(PREFIX + "floor")
    f = hs.pbr_layer(g, "walls.earth_floor", tint=_tint("walls.earth_floor", FLOOR),
                     roughness_scale=_rough_scale("walls.earth_floor", 0.88))
    px, py, pz = _position(g)
    door = next(o for o in L.wall_runs()["front"].openings if o.kind == "door")
    dx = g.math("SUBTRACT", px, (door.u0 + door.u1) / 2)
    dist = g.math("SQRT", g.math("ADD", g.math("MULTIPLY", dx, dx),
                                 g.math("MULTIPLY", g.math("SUBTRACT", py, fy0), g.math("SUBTRACT", py, fy0))))
    worn = g.math("MULTIPLY", g.map_range(dist, 1.8, 0.4, 0.0, 1.0, interpolation="SMOOTHSTEP"),
                  hs.mask_noise(g, scale_m=0.5, threshold=0.3, softness=0.4, seed=41))
    col = g.mix(worn, f.color, _scale_col(g, f.color, 0.75), "RGBA")
    edge = g.math("MAXIMUM", g.map_range(g.math("ABSOLUTE", px), fx1 - 0.25, fx1, 0.0, 1.0),
                  g.map_range(g.math("ABSOLUTE", py), fy1 - 0.25, fy1, 0.0, 1.0))
    col = g.mix(g.math("MULTIPLY", edge, 0.45), col, _mul_col(g, col, _ratio(DUST, FLOOR)), "RGBA")
    rough = g.mix(worn, f.roughness, 0.42, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rough, ao=f.ao, height=f.height, normal=f.normal),
                       displacement="bump", ao_strength=0.5)
    zt = pl["floor_z"]
    floor = hs.make_box(PREFIX + "floor", (fx1 - fx0, fy1 - fy0, 0.06), anchor=(0, 0, 1), bevel=0.005,
                        max_edge_m=0.5, collection=coll)
    floor.location = ((fx0 + fx1) / 2, (fy0 + fy1) / 2, zt)
    dd = L.door_details()
    sill = hs.make_box(PREFIX + "floor_doorway", (door.u1 - door.u0 - 0.004, abs(dd["threshold"]["y"][1] - fy0), 0.06),
                       anchor=(0, 1, 1), bevel=0.005, collection=coll)
    sill.location = ((door.u0 + door.u1) / 2, fy0 + 0.001, zt - 0.0005)
    for o in (floor, sill):
        o.data.materials.append(mat)
    return [floor, sill]


def _timber_material(name, soot_attr=False):
    mat, g = hs.new_material(name)
    t = hs.pbr_layer(g, "timber.structural_posts_beams", space="object", rotation_deg=90, tile_scale=2.0,
                     random_offset=1.0, random_flip=True, random_tint=(0.01, 0.1, 0.15),
                     tint=_tint("timber.structural_posts_beams", "#86684a"))
    col = t.color
    if soot_attr:
        soot = hs.mask_attribute(g, "soot")
        col = g.mix(g.math("MULTIPLY", soot, 0.9), col, _lin(SOOT), "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=t.roughness, ao=t.ao, height=t.height, normal=t.normal),
                       displacement="bump", ao_strength=0.5)
    return mat


def _build_lintels(coll):
    objs = []
    mat = _timber_material(PREFIX + "lintel_wood")
    sooty = _timber_material(PREFIX + "lintel_wood_sooty", soot_attr=True)
    for run in L.wall_runs().values():
        geo = WallGeo.__new__(WallGeo)
        geo.run, geo.long = run, run.axis == "x"
        geo.inward = 1.0 if run.face_in > run.face_out else -1.0
        for o in run.openings:
            lt = o.lintel
            length = lt["u1"] - lt["u0"]
            tw, th = lt["timbers"][0]
            pieces = [(0.0 + tw / 2, lt["z0"] + th / 2, tw, th), (tw + lt["timbers"][1][0] / 2, lt["z0"] + th / 2,
                                                                 lt["timbers"][1][0], th)]
            if lt["inner_plank"]:
                pw, pt = lt["inner_plank"]
                pieces.append((lt["depth_from_outer_face"] + pw / 2 - 0.002, lt["z0"] + pt / 2, pw - 0.004, pt))
            for k, (wc, zc, wd, hz) in enumerate(pieces):
                name = "%slintel_%s_%d" % (PREFIX, o.id, k)
                b = hs.make_board(name, length=length, width=wd - 0.003, thickness=hz - 0.002, bevel=0.006,
                                  defects=0.4, seed=_seed(name) % 1000, collection=coll)
                start = geo.world(lt["u0"], zc, wc)
                b.location = start
                if not geo.long:
                    b.rotation_euler = (0.0, 0.0, math.radians(90.0))
                if o.id == "D1":
                    cu = (o.u0 + o.u1) / 2
                    hs.set_float_attribute(b, "soot", lambda p, n, cu=cu, lu=lt["u0"]:
                                           max(0.0, 1.0 - abs(lu + p.x - cu) / 0.75) * (0.55 + 0.45 * max(0.0, -n.z)))
                    b.data.materials.append(sooty)
                else:
                    b.data.materials.append(mat)
                objs.append(b)
    return objs


def _build_daub_band(coll):
    g_ = L.gables()
    band = g_["east"]["daub_band"]
    x_out, x_board = band["outer_face_x"], -g_["board_outer_face_x"]
    y0, y1 = g_["board_y"]
    z0, z1 = band["z"]
    rng = np.random.default_rng(_seed("daub"))
    n_y, n_z = 120, 10
    bm = bmesh.new()
    grid = []
    for j in range(n_z + 1):
        row = []
        for i in range(n_y + 1):
            y = y0 + (y1 - y0) * i / n_y
            top = z1 + 0.03 * (mnoise.noise(Vector((y * 3.0, 0.5, 0.0))) + 0.5 * mnoise.noise(Vector((y * 11.0, 2.0, 0.0))))
            z = z0 + (top - z0) * j / n_z
            thick = (x_board - x_out) * (1.0 - (j / n_z) ** 3 * 0.85)
            x = x_board - thick + 0.004 * mnoise.noise(Vector((y * 6.0, z * 6.0, 1.0)))
            row.append(bm.verts.new((x, y, z)))
        grid.append(row)
    for j in range(n_z):
        for i in range(n_y):
            f = bm.faces.new((grid[j][i], grid[j + 1][i], grid[j + 1][i + 1], grid[j][i + 1]))
            f.smooth = True
    bm.normal_update()
    for f in bm.faces:
        if f.normal.x > 0:
            f.normal_flip()
    obj = hs.object_from_bmesh(PREFIX + "daub_band", bm, collection=coll)
    sol = obj.modifiers.new("thickness", "SOLIDIFY")
    sol.thickness = 0.006
    sol.offset = -1.0
    mat, g = hs.new_material(PREFIX + "daub")
    d = hs.pbr_layer(g, "walls.daub_hand_smeared", tint=_tint("walls.daub_hand_smeared", "#a87a52"),
                     roughness_scale=_rough_scale("walls.daub_hand_smeared", 0.9))
    hs.finish_material(mat, g, d, displacement="bump", ao_strength=0.6)
    obj.data.materials.append(mat)
    return [obj]


# =============================================================================================
def build_wall(run, coll):
    """One wall run: story images, base mesh, outer and interior materials. Returns [outer, inside]."""
    cv, chans = _paint_story(run)
    imgs = [_image("%sstory_%s_%s" % (PREFIX, run.name, k), c) for k, c in zip("abc", chans)]
    geo = WallGeo(run)
    obj = geo.build(PREFIX + run.name, cv, coll)
    inside = _split_off(obj, 1, PREFIX + run.name + "_inside")
    obj.data.materials.append(_outer_material(run, imgs))
    inside.data.materials.append(_inner_material())
    hs.add_adaptive_subdivision(obj, edge_length_m=WALL_DICING_M)
    return [obj, inside]


def _split_off(obj, material_index, name):
    """Move the faces with ``material_index`` into a new object; both keep every vertex attribute."""
    other = obj.copy()
    other.data = obj.data.copy()
    other.name = other.data.name = name
    for o in obj.users_collection:
        o.objects.link(other)
    for target, keep in ((obj, lambda f: f.material_index != material_index),
                         (other, lambda f: f.material_index == material_index)):
        bm = bmesh.new()
        bm.from_mesh(target.data)
        bmesh.ops.delete(bm, geom=[f for f in bm.faces if not keep(f)], context="FACES")
        for f in bm.faces:
            f.material_index = 0
        bm.to_mesh(target.data)
        bm.free()
    return other


# Micro-polygon edge of the displaced render shells (object space, camera independent): about 52 m2
# of outer render at 4 mm is 6.5 M micro-triangles, ~1.1 GB (PIPELINE_NOTES 6).
WALL_DICING_M = float(os.environ.get("HOMESTEAD_WALL_DICING_M", "0.004"))


def build(scene=None) -> list:
    """Build every element owned by "walls" (see the module docstring); returns the new objects."""
    coll = hs.get_collection(COLLECTION, scene=scene)
    objs = []
    objs += _build_plinth(coll)
    objs += _build_floor(coll)
    for run in L.wall_runs().values():
        objs += build_wall(run, coll)
    objs += _build_lintels(coll)
    objs += _build_daub_band(coll)
    return objs


if __name__ == "__main__":
    import time
    t0 = time.time()
    hs.reset_scene()
    out = build()
    print("walls: %d objects, %d polygons, %.1f s" % (len(out), sum(len(o.data.polygons) for o in out), time.time() - t0))
