#!/usr/bin/env python3
"""Homestead detail module "roof": the corrugated iron and everything nailed to it.

Replaces the grey slabs of blockout.build_roof() with:
    * every corrugated sheet of layout.sheet_columns() as its own object: a true 76 mm sinusoidal
      profile 18 mm deep (geometry, so it reads in silhouette at eaves and verges), 2 mm modelled
      thickness (Solidify), side and end laps stacked in laying order and lifted at their free edges,
      eave ends staggered, curled corners, shallow dents along the purlins, holes in the heaviest rust,
      lean-to sheets cut along the hip;
    * the galvanised roll-top ridge cap in lapped lengths (one beaten from a blue drum, one lifted at
      its west end), wings hammered into the valleys;
    * the creased hip cap with hammer dents; the flashing against the east gable;
    * roofing nails with 25 mm washers on every purlin line (every second or third crest) and on the
      ridge cap and flashing;
    * the tar patch (main front, column 4, lower row) and the tin patch (east lean-to).

Usage::

    import roof
    objs = roof.build()            # -> list of objects, all in the collection "hs_roof"

Every sheet carries float attributes that drive its material (ART_DIRECTION 3.9): ``crest``
(0 valley .. 1 crest), ``rust`` (cut ends, the last 100..150 mm at the eave, laps, nail halos, under
the caps), ``streak`` (rust runs down the valleys below nail rows and laps), ``dust`` (red dust in
the lean-to valleys) and ``srust`` (how rusty the sheet is, for its underside). One material per
state (G1, G2, R1, R2, PX) on top and one underside material (zinc with white-rust blotches, soot
inside the house and above D1). Sheets follow timber.roof_deform_dz, the same ridge and beam sag as
the purlins they rest on. Units: metres, Z up, front faces -Y.
"""
from __future__ import annotations

import math
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bpy  # noqa: E402
import bmesh  # noqa: E402
from mathutils import Matrix, Vector  # noqa: E402

import common as hs  # noqa: E402
import layout as L  # noqa: E402
import timber as tb  # noqa: E402

PART = "roof"
COLLECTION = "hs_roof"
PREFIX = "hs_rf_"

P = L.CORRUGATION_PITCH           # 0.076
D = L.CORRUGATION_DEPTH           # 0.018 (underside, valley to crest)
T = L.SHEET_THICKNESS             # 0.002 modelled
U_STEPS = 8                       # vertices per corrugation across the sheet
S_STEP = 0.09                     # base spacing down the slope
S_FINE = 0.012                    # spacing near nail lines, ends and laps
LAP_GAP = 0.0006                  # air between stacked sheets
CAP_T = 0.0015                    # ridge / hip cap and flashing thickness
HIP_N = Vector((1.0, -1.0, 0.0)).normalized()

PURLIN_S = {
    "main_front": L.MAIN_PURLIN_S_FRONT,
    "main_back": L.MAIN_PURLIN_S_BACK,
    "front_leanto": tuple(t / math.cos(math.radians(L.LEANTO_PITCH)) for t in L.LEANTO_PURLIN_T_POS),
    "east_leanto": tuple(t / math.cos(math.radians(L.LEANTO_PITCH)) for t in L.LEANTO_PURLIN_T_POS),
}
STATE_RUST_FACTOR = {"G1": 0.55, "G2": 0.85, "R1": 0.7, "R2": 0.6, "PX": 1.0}
STATE_SRUST = {"G1": 0.0, "G2": 0.2, "R1": 0.6, "R2": 1.0, "PX": 0.4}


def collection(scene=None):
    """The collection ``hs_roof`` (created on first use)."""
    return hs.get_collection(COLLECTION, scene=scene)


def _region(plane_name):
    return "main" if plane_name.startswith("main") else "leanto"


def _smooth(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def profile(u_rel):
    """Underside height (m) of the corrugation at ``u_rel`` metres from the sheet edge (valley at 0)."""
    return D * (0.5 - 0.5 * np.cos(2.0 * np.pi * u_rel / P))


# ------------------------------------------------------------------------------------- plane frames
class PlaneFrame:
    """Sheet-plane coordinates of one roof plane: u along the eave axis (world X or Y), s down the
    slope from the top edge, h along the plane normal (0 = sheet plane = purlin tops)."""

    def __init__(self, plane):
        self.plane = plane
        self.o = Vector(plane.corners[0])
        self.e = Vector((1.0, 0.0, 0.0)) if plane.eave_axis == "x" else Vector((0.0, 1.0, 0.0))
        c, s = math.cos(math.radians(plane.pitch_deg)), math.sin(math.radians(plane.pitch_deg))
        self.f = Vector((plane.fall[0] * c, plane.fall[1] * c, -s))
        self.n = Vector(plane.normal).normalized()
        self.sign = 1.0 if self.e.cross(self.f).dot(self.n) > 0 else -1.0
        self.u0 = self.o.dot(self.e)

    def world(self, u, s, h):
        """World points (N x 3 array) of sheet-plane coordinates (arrays)."""
        e, f, n, o = (np.array(v) for v in (self.e, self.f, self.n, self.o))
        return (o[None, :] + e[None, :] * (np.asarray(u) - self.u0)[:, None] + f[None, :] * np.asarray(s)[:, None]
                + n[None, :] * np.asarray(h)[:, None])

    def to_plane(self, pts):
        """(u, s, h) arrays of world points."""
        pts = np.asarray(pts)
        rel = pts - np.array(self.o)[None, :]
        return (rel @ np.array(self.e) + self.u0, rel @ np.array(self.f), rel @ np.array(self.n))

    def matrix(self, u_ref):
        """Object matrix: origin on the top edge at u_ref, local X along +-u, Y down the slope, Z normal."""
        x = self.e * self.sign
        m = Matrix((x, self.f, self.n)).transposed().to_4x4()
        m.translation = self.o + self.e * (u_ref - self.u0)
        return m


# ------------------------------------------------------------------------------------- sheet layout
class Sheet:
    """One corrugated sheet: extent in plane coordinates, state, stacking order and its defects."""

    def __init__(self, plane_name, col, row, lo, hi, s0, s1, state, order, patch=False):
        self.plane_name, self.col, self.row = plane_name, col, row
        self.lo, self.hi, self.s0, self.s1 = lo, hi, s0, s1
        self.state, self.order, self.patch = state, order, patch
        self.name = "%s_c%02d_r%d%s" % (plane_name, col, row, "_patch" if patch else "")
        self.rng = tb.rng("sheet", self.name)
        self.below = []           # sheets this one lies on
        self.nails = []           # (u, s)
        self.curls = []           # (u, s, amp)
        self.dents = []           # (u, s, radius, depth)
        self.lift = self.rng.uniform(0.003, 0.010)
        self.rock = self.rng.uniform(0.0, 0.003)

    def inside(self, u, s, grow=0.0):
        """Signed distance-like inside measure of the sheet rectangle (positive inside)."""
        return np.minimum(np.minimum(u - self.lo + grow, self.hi - u + grow), np.minimum(s - self.s0 + grow, self.s1 - s + grow))


def plan_sheets(plane_name, plane=None, cols=None, purlins=None, special=None):
    """All sheets of a plane with stacking, nails, curls and dents decided (deterministic).

    The homestead's planes come from the layout by name. Another building passes its own
    ``plane`` (a layout.RoofPlane), ``cols`` (layout.columns_for), ``purlins`` (distances of the purlin
    lines down the slope, m) and ``special`` (as layout.SHEET_SPECIALS, may be empty)."""
    plane = plane or L.roof_planes()[plane_name]
    cols = cols or L.sheet_columns(plane_name)
    direction = plane.laid_from[1]
    lay = sorted(cols, key=lambda c: c.lo * direction)
    lay_index = {c.index: i for i, c in enumerate(lay)}
    r = tb.rng("plan", plane_name)
    sheets = []
    for c in cols:
        rows = sorted(c.rows, key=lambda rw: -rw[0])        # eave sheet first
        for k, (s0, s1, state) in enumerate(rows):
            row = len(rows) - 1 - k                          # 0 = top row
            if s1 >= plane.slope_length - 1e-3:              # eave end staggers +-20 mm
                st = r.uniform(-0.02, 0.02)
                if r.random() < 0.1:
                    st = r.choice((-0.04, 0.04))
                s1 = s1 + st
            sheets.append(Sheet(plane_name, c.index, row, c.lo, c.hi, s0, s1, state, (lay_index[c.index], k)))
    special = L.SHEET_SPECIALS.get(plane_name, {}) if special is None else special
    for ci in special.get("patch_piece_columns", ()):
        c = next(c for c in cols if c.index == ci)
        a, b = special["patch_piece_rows"]
        state = "R2" if ci % 2 else "PX"
        sheets.append(Sheet(plane_name, ci, 9, c.lo + 0.0, c.hi, a, b, state, (99, ci), patch=True))
    sheets.sort(key=lambda sh: sh.order)
    for i, sh in enumerate(sheets):
        for other in sheets[:i]:
            if other.lo < sh.hi and sh.lo < other.hi and other.s0 < sh.s1 and sh.s0 < other.s1:
                sh.below.append(other)
    # nails: every second or third crest on each purlin line, only where the sheet is on top
    purlins = PURLIN_S[plane_name] if purlins is None else purlins
    for sh in sheets:
        step = sh.rng.choice((2, 2, 3))
        off = sh.rng.randint(0, step - 1)
        for sp in purlins:
            if not (sh.s0 + 0.03 < sp < sh.s1 - 0.03):
                continue
            for k in range(off, 11, step):
                u = sh.lo + P / 2 + k * P
                covered = any(o.order > sh.order and o.lo < u < o.hi and o.s0 < sp < o.s1 for o in sheets)
                if covered:
                    continue
                if sh.rng.random() < 0.06:
                    continue                                    # a nail lost
                sh.nails.append((u, sp + sh.rng.uniform(-0.006, 0.006)))
        # dents along the purlin lines (where people stood), 150..300 wide, 5..10 deep
        for _ in range(sh.rng.choice((0, 0, 1, 1, 2))):
            sp = sh.rng.choice(purlins)
            if sh.s0 + 0.1 < sp < sh.s1 - 0.1:
                sh.dents.append((sh.rng.uniform(sh.lo + 0.1, sh.hi - 0.1), sp + sh.rng.uniform(-0.15, 0.15),
                                 sh.rng.uniform(0.075, 0.15), sh.rng.uniform(0.005, 0.010)))
    # curled eave corners: at least two per plane, only on corners that are free (verge or on top)
    eave_sheets = [sh for sh in sheets if sh.s1 > plane.slope_length - 0.1 and not sh.patch]
    r.shuffle(eave_sheets)
    n_curl = max(2, int(len(eave_sheets) * 0.35))
    for sh in eave_sheets[:n_curl]:
        lo_free = not any(o.order > sh.order and o.lo < sh.lo + 0.01 < o.hi for o in sheets)
        hi_free = not any(o.order > sh.order and o.lo < sh.hi - 0.01 < o.hi for o in sheets)
        corners = ([sh.lo] if lo_free else []) + ([sh.hi] if hi_free else [])
        if corners:
            sh.curls.append((r.choice(corners), sh.s1, r.uniform(0.010, 0.025)))
    return plane, sheets


# --------------------------------------------------------------------------------------- geometry
def _s_samples(sh, purlins, extra=()):
    keys = [sh.s0, sh.s1]
    fine = [(sh.s0, sh.s0 + 0.06), (sh.s1 - 0.16, sh.s1)]
    for sp in list(purlins) + list(extra):
        fine.append((sp - 0.05, sp + 0.05))
    for o in sh.below:
        for edge in (o.s0, o.s1):
            fine.append((edge - 0.04, edge + 0.04))
    s = sh.s0
    vals = [s]
    while s < sh.s1:
        step = S_STEP
        for a, b in fine:
            if a - S_STEP < s < b:
                step = S_FINE
                break
        s = min(sh.s1, s + step)
        vals.append(s)
    return np.array(sorted(set(round(v, 5) for v in vals + keys)))


def sheet_height(sh, u, s):
    """Underside height (m above the sheet plane) of sheet ``sh`` at plane coords (u, s)."""
    prof = profile(u - sh.lo)
    dent = np.zeros_like(u)
    for (du, ds, rad, depth) in sh.dents:
        dent = np.maximum(dent, (depth / D) * np.exp(-(((u - du) / rad) ** 2 + ((s - ds) / (rad * 1.3)) ** 2)))
    h = prof * (1.0 - np.clip(dent, 0.0, 0.7))
    mine = sh.inside(u, s)
    for o in sh.below:
        ins = o.inside(u, s)
        h = h + (T + LAP_GAP) * _smooth(-0.03, 0.0, ins)
        # free edge of this sheet lifting off the one below
        edge = np.clip(1.0 - mine / 0.12, 0.0, 1.0) ** 2
        wav = 0.55 + 0.45 * np.sin((u + s) * 7.0 + sh.lo * 13.0)
        h = h + sh.lift * edge * _smooth(0.0, 0.05, ins) * wav
    for (cu, cs, amp) in sh.curls:
        du = np.clip(1.0 - np.abs(u - cu) / 0.28, 0.0, 1.0)
        ds = np.clip(1.0 - np.abs(s - cs) / 0.38, 0.0, 1.0)
        h = h + amp * (du ** 2) * (ds ** 2)
    h = h + sh.rock * np.clip((s - sh.s0) / max(sh.s1 - sh.s0, 0.1), 0, 1) ** 2
    return h


def _sheet_mesh(frame, sh, purlins):
    """World vertices, quads and per-vertex (u, s, top-h) of one sheet's top surface."""
    n_u = 11 * U_STEPS + 1
    us = sh.lo + np.linspace(0.0, sh.hi - sh.lo, n_u)
    ss = _s_samples(sh, purlins, [n[1] for n in sh.nails[:0]])
    U, S = np.meshgrid(us, ss, indexing="xy")
    U, S = U.ravel(), S.ravel()
    H = sheet_height(sh, U, S) + T
    pts = frame.world(U, S, H)
    faces = []
    n_s = len(ss)
    for j in range(n_s - 1):
        for i in range(n_u - 1):
            a = j * n_u + i
            faces.append((a, a + 1, a + 1 + n_u, a + n_u))
    return pts, faces


def _attributes(plane, frame, sh, sheets, U, S, H, top_cap=False):
    """Per-vertex material masks of one sheet (numpy arrays). ``top_cap``: another building's plane has
    a cap or flashing over its top edge (the homestead's planes are known by name)."""
    crest = np.clip(profile(U - sh.lo) / D, 0.0, 1.0)
    rust = 1.0 - _smooth(0.0, sh.rng.uniform(0.1, 0.16), sh.s1 - S)                 # eave / cut end
    rust = np.maximum(rust, 0.55 * (1.0 - _smooth(0.0, 0.05, S - sh.s0)))           # top end
    rust = np.maximum(rust, 0.6 * (1.0 - _smooth(0.0, 0.05, np.minimum(U - sh.lo, sh.hi - U))))  # side edges
    for o in sheets:
        if o is sh:
            continue
        if o.lo - 0.05 < sh.hi and sh.lo < o.hi + 0.05 and o.s0 - 0.05 < sh.s1 and sh.s0 < o.s1 + 0.05:
            ins = o.inside(U, S, grow=0.045)
            rust = np.maximum(rust, 0.5 * _smooth(0.0, 0.02, ins) * (1.0 - _smooth(0.05, 0.09, ins)))
    streak = np.zeros_like(U)
    for (nu, ns) in sh.nails:
        d = np.hypot(U - nu, S - ns)
        rust = np.maximum(rust, 1.0 - _smooth(0.01, 0.032, d))
        length = sh.rng.uniform(0.3, 1.2)
        for side in (-0.5, 0.5):
            if sh.rng.random() < 0.7:
                vu = nu + side * P
                w = sh.rng.uniform(0.008, 0.014)
                along = np.clip(1.0 - (S - ns) / length, 0.0, 1.0) * _smooth(-0.005, 0.02, S - ns)
                streak = np.maximum(streak, (1.0 - _smooth(w * 0.4, w, np.abs(U - vu))) * along)
    # runs below the end lap of the sheet above
    for o in sheets:
        if o.order > sh.order and o.s1 < sh.s1 and o.lo < sh.hi and sh.lo < o.hi and o.s1 > sh.s0:
            for k in range(11):
                if sh.rng.random() < 0.35:
                    vu = sh.lo + k * P
                    length = sh.rng.uniform(0.2, 0.7)
                    along = np.clip(1.0 - (S - o.s1) / length, 0.0, 1.0) * (S > o.s1)
                    streak = np.maximum(streak, (1.0 - _smooth(0.004, 0.012, np.abs(U - vu))) * along * 0.8)
    if plane.name.startswith("main") or (not plane.name.endswith("leanto") and top_cap):
        rust = np.maximum(rust, 0.6 * (1.0 - _smooth(0.08, 0.26, S)))                # under the ridge cap
    elif plane.name.endswith("leanto"):
        pts = frame.world(U, S, H)
        dh = np.abs(pts[:, 0] - pts[:, 1] + 1.0) / math.sqrt(2.0)
        rust = np.maximum(rust, 0.6 * (1.0 - _smooth(0.1, 0.24, dh)))                # under the hip cap
        if plane.name == "east_leanto":
            rust = np.maximum(rust, 0.6 * (1.0 - _smooth(0.08, 0.2, S)))             # under the flashing
    rust = np.clip(rust * STATE_RUST_FACTOR[sh.state], 0.0, 1.0)
    dust = (1.0 - crest) ** 1.5 * (0.95 if plane.pitch_deg < 20.0 else 0.42)        # lies on low pitches
    dust = dust * (0.75 + 0.25 * _smooth(sh.s0, sh.s1, S))                          # gathers down-slope
    return {"crest": crest, "rust": rust, "streak": streak, "dust": dust,
            "srust": np.full_like(U, STATE_SRUST[sh.state])}


def _clip_to_hip(bm, plane_name):
    """Cut a lean-to sheet along the hip line (vertical plane x - y = -1) and drop the far side."""
    geom = bm.verts[:] + bm.edges[:] + bm.faces[:]
    keep_positive = plane_name == "front_leanto"
    bmesh.ops.bisect_plane(bm, geom=geom, dist=1e-6, plane_co=Vector(L.HIP_TOP), plane_no=HIP_N,
                           clear_inner=keep_positive, clear_outer=not keep_positive)


def _punch_holes(bm, sh, frame):
    """Rust holes, 5..40 mm, along the eave end and the nail lines of the heaviest-rusted sheets."""
    centres = []
    for _ in range(sh.rng.randint(3, 7)):
        if sh.rng.random() < 0.6:
            centres.append((sh.rng.uniform(sh.lo + 0.02, sh.hi - 0.02), sh.s1 - sh.rng.uniform(0.02, 0.12),
                            sh.rng.uniform(0.004, 0.02)))
        elif sh.nails:
            nu, ns = sh.rng.choice(sh.nails)
            centres.append((nu + sh.rng.uniform(-0.04, 0.04), ns + sh.rng.uniform(0.01, 0.05), sh.rng.uniform(0.003, 0.01)))
    if not centres:
        return
    doomed = []
    for f in bm.faces:
        c = f.calc_center_median()
        u, s, _h = frame.to_plane([tuple(c)])
        for cu, cs, rad in centres:
            if math.hypot(u[0] - cu, s[0] - cs) < rad:
                doomed.append(f)
                break
    if doomed:
        bmesh.ops.delete(bm, geom=doomed, context="FACES")


def build_sheet(B, plane, frame, sh, sheets, purlins=None, deform=None, top_cap=False):
    """One sheet object: top surface grid, clipped, holed, deformed, solidified, with attributes.

    For another building's plane pass ``purlins`` (as plan_sheets), ``deform(x, y, z) -> dz`` (m, the
    sag its purlins follow; default none) and ``top_cap`` (see _attributes). ``B`` needs ``coll``,
    ``objects``, ``nails``, ``sheet_mats`` (by state) and ``underside``: a :class:`_Roof` will do."""
    homestead = purlins is None
    purlins = PURLIN_S[plane.name] if homestead else purlins
    if homestead:
        region = _region(plane.name)
        deform = lambda x, y, z: tb.roof_deform_dz(x, y, z, region)  # noqa: E731
    elif deform is None:
        deform = lambda x, y, z: 0.0  # noqa: E731
    pts, faces = _sheet_mesh(frame, sh, purlins)
    bm = bmesh.new()
    vs = [bm.verts.new(tuple(p)) for p in pts]
    for f in faces:
        bm.faces.new([vs[i] for i in f])
    # orient faces upward (along the plane normal)
    n_world = frame.n
    bm.normal_update()
    bm.faces.ensure_lookup_table()
    if bm.faces[len(bm.faces) // 2].normal.dot(n_world) < 0:
        bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    if homestead and plane.name.endswith("leanto"):
        co = np.array([tuple(v.co) for v in bm.verts])
        side = co[:, 0] - co[:, 1] + 1.0
        if (plane.name == "front_leanto" and side.min() < 0) or (plane.name == "east_leanto" and side.max() > 0):
            _clip_to_hip(bm, plane.name)
    if sh.state == "R2":
        _punch_holes(bm, sh, frame)
    if not bm.faces:
        bm.free()
        return None
    co = np.array([tuple(v.co) for v in bm.verts])
    U, S, H = frame.to_plane(co)
    attrs = _attributes(plane, frame, sh, sheets, U, S, H, top_cap=top_cap)
    dz = np.array([deform(p[0], p[1], p[2]) for p in co])
    co[:, 2] += dz
    mtx = frame.matrix(sh.lo)
    inv = np.array(mtx.inverted())
    local = co @ inv[:3, :3].T + inv[:3, 3][None, :]
    for v, p in zip(bm.verts, local):
        v.co = Vector(p)
    name = getattr(B, "prefix", PREFIX) + "sheet_" + sh.name
    mesh = bpy.data.meshes.new(name)
    bm.to_mesh(mesh)
    bm.free()
    for k, arr in attrs.items():
        a = mesh.attributes.new(k, "FLOAT", "POINT")
        a.data.foreach_set("value", arr.astype(np.float32).tolist())
    obj = bpy.data.objects.new(name, mesh)
    B.coll.objects.link(obj)
    obj.matrix_world = mtx
    mesh.materials.append(B.sheet_mats[sh.state])
    mesh.materials.append(B.underside)
    hs.shade_smooth_by_angle(obj, 70.0)
    mod = obj.modifiers.new("thickness", "SOLIDIFY")
    mod.thickness = T
    mod.offset = -1.0
    mod.use_even_offset = True
    mod.use_rim = True
    mod.material_offset = 1
    mod.material_offset_rim = 0
    B.objects.append(obj)
    # nails on this sheet, in world space
    for (nu, ns) in sh.nails:
        h = float(sheet_height(sh, np.array([nu]), np.array([ns]))[0]) + T
        p = frame.world([nu], [ns], [h])[0]
        p[2] += deform(p[0], p[1], p[2])
        B.nails.append((Vector(p), frame.n, sh.state))
    return obj


# ---------------------------------------------------------------------------------------- caps
def _grid_object(B, name, pts, n_u, n_v, attrs, materials, thickness=CAP_T, flip=False, smooth=70.0):
    """Object from a (n_v x n_u) grid of world points (identity transform), with Solidify."""
    faces = []
    for j in range(n_v - 1):
        for i in range(n_u - 1):
            a = j * n_u + i
            faces.append((a, a + n_u, a + 1 + n_u, a + 1) if flip else (a, a + 1, a + 1 + n_u, a + n_u))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(p) for p in pts], [], faces)
    mesh.update()
    for k, arr in attrs.items():
        a = mesh.attributes.new(k, "FLOAT", "POINT")
        a.data.foreach_set("value", np.asarray(arr, dtype=np.float32).tolist())
    for m in materials:
        mesh.materials.append(m)
    obj = bpy.data.objects.new(name, mesh)
    B.coll.objects.link(obj)
    hs.shade_smooth_by_angle(obj, smooth)
    mod = obj.modifiers.new("thickness", "SOLIDIFY")
    mod.thickness = thickness
    mod.offset = -1.0
    mod.use_even_offset = True
    mod.use_rim = True
    mod.material_offset = 1 if len(materials) > 1 else 0
    B.objects.append(obj)
    return obj


def build_ridge_cap(B):
    """Roll-top ridge cap in 1.8 m lengths lapped 0.15 from the east verge; the fourth length is the
    drum strip; the third is lifted 25 mm at its west end; wings hammered into the valleys."""
    rh = L.ridge_and_hip()
    (xa, _, _), (xb, _, _) = rh["ridge_line"]
    length, lap = rh["ridge_cap_length"], rh["ridge_cap_lap"]
    girth = rh["ridge_cap_girth"]
    rr = 0.026
    zc = rh["ridge_cap_top_z"] - rr
    tan30 = math.tan(math.radians(L.MAIN_PITCH))
    lo1 = L.sheet_columns("main_front")[0].lo
    pieces = []
    x = xa - 0.01
    k = 0
    while x < xb - 0.05:
        pieces.append((x, min(x + length, xb + 0.012), k))
        x += length - lap
        k += 1
    # cross profile: list of (y, z_offset_from_crest_or_absolute)
    roll = [(rr * math.cos(a), zc + rr * math.sin(a)) for a in np.linspace(math.radians(-25), math.radians(205), 13)]
    wing_len = (girth - rr * math.radians(230)) / 2.0
    r = tb.rng("ridge")
    for (x0, x1, idx) in pieces:
        n_x = max(4, int((x1 - x0) / (P / 8)) + 1)
        xs = np.linspace(x0, x1, n_x)
        ys = []
        # east wing (y<0 is front): from the wing edge to the roll
        n_w = 9
        for i in range(n_w):
            ys.append(("wing", -(rr + 0.012) - wing_len * (1 - i / (n_w - 1)) * math.cos(math.radians(30))))
        for yv, zv in reversed(roll):
            ys.append(("roll", (yv, zv)))
        for i in range(n_w):
            ys.append(("wing", (rr + 0.012) + wing_len * (i / (n_w - 1)) * math.cos(math.radians(30))))
        lifted = idx == 2
        layer = (idx % 2) * (CAP_T + 0.0005)
        pts, crest_a, rust_a, streak_a = [], [], [], []
        for kind, val in ys:
            for xv in xs:
                if kind == "roll":
                    yv, zv = val
                    z = zv + layer
                    edge = 0.0
                else:
                    yv = val
                    plane_z = L.main_roof_z(yv)
                    crest_top = plane_z + D + T + 0.0012
                    ay = abs(yv)
                    t_edge = (ay - (rr + 0.012)) / (wing_len * math.cos(math.radians(30)))
                    # wing rises from the crests to the roll base
                    rise = max(0.0, 1.0 - t_edge / 0.35) ** 2 * (zc - rr * 0.4 - crest_top)
                    valley = 1.0 - (0.5 - 0.5 * math.cos(2 * math.pi * (xv - lo1) / P)) * 1.0
                    scallop = 0.55 * D * valley * _smooth(0.45, 0.95, t_edge)
                    z = crest_top + rise - scallop + layer
                    edge = float(_smooth(0.7, 1.0, t_edge))
                if lifted:
                    z += 0.025 * max(0.0, (xv - (x1 - 0.45)) / 0.45) ** 2
                dz = tb.roof_deform_dz(xv, yv, z, "main")
                pts.append((xv, yv, z + dz))
                crest_a.append(1.0 if kind == "roll" else 0.5)
                lapr = max(0.0, 1.0 - min(xv - x0, x1 - xv) / 0.12)
                rust_a.append(min(1.0, 0.45 * edge + 0.6 * lapr + (0.5 if idx == 3 else 0.0)))
                streak_a.append(0.0)
        mat = B.cap_mats["drum"] if idx == rh["ridge_cap_drum_strip_index"] - 1 else B.cap_mats["G2" if idx % 2 == 0 else "R1"]
        obj = _grid_object(B, PREFIX + "ridge_cap_%d" % idx, pts, n_x, len(ys),
                           {"rust": rust_a, "crest": crest_a, "streak": streak_a,
                            "dust": [0.0] * len(pts), "srust": [0.5] * len(pts)}, [mat, B.underside], flip=False)
        _fix_up_normals(obj)
        # nails through every second crest on both wings
        for xv in np.arange(lo1 + P / 2, x1, 2 * P):
            if xv < x0 + 0.03 or xv > x1 - 0.03 or (lifted and xv > x1 - 0.2):
                continue
            for sgn in (-1, 1):
                yv = sgn * (rr + 0.012 + wing_len * 0.55 * math.cos(math.radians(30)))
                z = L.main_roof_z(yv) + D + T + 0.0012 + CAP_T + layer
                p = Vector((xv, yv, z + tb.roof_deform_dz(xv, yv, z, "main")))
                B.nails.append((p, Vector((0, sgn * 0.5, 0.866)), "G2"))


def _fix_up_normals(obj):
    """Make the faces of a cap grid point up (Solidify then grows downwards)."""
    mesh = obj.data
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bm.normal_update()
    up = sum(f.normal.z * f.calc_area() for f in bm.faces)
    if up < 0:
        bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    bm.to_mesh(mesh)
    bm.free()
    hs.shade_smooth_by_angle(obj, 70.0)


def _leanto_top(x, y):
    """Crest-top height of the lean-to sheets at plan (x, y), whichever lean-to covers it."""
    zf = L.LEANTO_Z_AT_WALL - (abs(y) - L.FACE_OUT_Y) * math.tan(math.radians(L.LEANTO_PITCH))
    ze = L.LEANTO_Z_AT_WALL - (abs(x) - L.FACE_OUT_X) * math.tan(math.radians(L.LEANTO_PITCH))
    return zf, ze


def build_hip_cap(B):
    """Flat strip creased over the hip, resting on the crests of both lean-tos, two hammer dents
    every 0.3 m."""
    rh = L.ridge_and_hip()
    top, foot = Vector(rh["hip_line"][0]), Vector(rh["hip_line"][1])
    d = foot - top
    d_plan = Vector((d.x, d.y, 0.0)).normalized()
    perp = Vector((-d_plan.y, d_plan.x, 0.0))
    half = rh["hip_cap_girth"] / 2
    length = Vector((d.x, d.y, 0)).length + 0.03
    n_t = int(length / 0.012) + 1
    ws = np.linspace(-half, half, 21)
    r = tb.rng("hip")
    dents = []
    t = 0.15
    while t < length - 0.1:
        for _ in range(2):
            dents.append((t + r.uniform(-0.05, 0.05), r.uniform(-0.05, 0.05), r.uniform(0.002, 0.004)))
        t += 0.3
    pts, rust = [], []
    for w in ws:
        for i in range(n_t):
            tt = length * i / (n_t - 1) - 0.0
            p = Vector((top.x, top.y, 0)) + d_plan * tt + perp * w
            zf, ze = _leanto_top(p.x, p.y)
            z = min(zf, ze) + D + T + 0.0012
            # soften the crease a little
            z += 0.004 * math.exp(-(w / 0.02) ** 2)
            for (dt, dw, dd) in dents:
                z -= dd * math.exp(-(((tt - dt) / 0.03) ** 2 + ((w - dw) / 0.025) ** 2))
            z += tb.roof_deform_dz(p.x, p.y, z, "leanto")
            pts.append((p.x, p.y, z))
            rust.append(min(1.0, 0.3 + 0.6 * max(0.0, abs(w) / half - 0.7) / 0.3 + (0.5 if tt > length - 0.15 else 0.0)))
    obj = _grid_object(B, PREFIX + "hip_cap", pts, n_t, len(ws),
                       {"rust": rust, "crest": [0.5] * len(pts), "streak": [0.0] * len(pts), "dust": [0.0] * len(pts),
                        "srust": [0.5] * len(pts)}, [B.cap_mats["G2"], B.underside])
    _fix_up_normals(obj)
    for tt in np.arange(0.12, length - 0.05, 0.3):
        for sgn in (-1, 1):
            p = Vector((top.x, top.y, 0)) + d_plan * tt + perp * sgn * half * 0.6
            zf, ze = _leanto_top(p.x, p.y)
            z = min(zf, ze) + D + T + 0.0012 + CAP_T
            z += tb.roof_deform_dz(p.x, p.y, z, "leanto")
            B.nails.append((Vector((p.x, p.y, z)), Vector((0, 0, 1)), "R1"))


def build_flashing(B):
    """Flat-iron flashing: upstand on the east gable's daub band to +3.80, apron 0.10 over the
    sheets, nailed at 0.25 m centres with rust running down from each nail."""
    rh = L.ridge_and_hip()
    (fx, fy0, fz), (_, fy1, _) = rh["flashing_line"]
    band_x = L.gables()["east"]["daub_band"]["outer_face_x"] - 0.0012
    apron = rh["flashing_apron"]
    top_z = rh["flashing_upstand_top_z"]
    ys = np.linspace(fy0, fy1, int((fy1 - fy0) / (P / 8)) + 1)
    lo1 = L.sheet_columns("east_leanto")[-1].lo
    prof = []
    for k in range(8):                                    # upstand, top down
        prof.append(("up", top_z - (top_z - (L.LEANTO_Z_AT_WALL + D + T + 0.004)) * k / 7))
    for k in range(1, 7):                                 # apron, out over the crests
        prof.append(("ap", apron * k / 6))
    nails_y = np.arange(fy0 + 0.12, fy1 - 0.05, 0.25)
    pts, rust, streak = [], [], []
    for kind, val in prof:
        for y in ys:
            if kind == "up":
                x, z = band_x, val
            else:
                x = band_x - val
                ze = L.east_leanto_z(x) + D + T + 0.0012
                valley = 1.0 - (0.5 - 0.5 * math.cos(2 * math.pi * (y - lo1) / P))
                z = ze - 0.4 * D * valley * (val / apron) ** 2 + (0.003 if val < 0.02 else 0.0)
            z += tb.roof_deform_dz(x, y, z, "leanto") if kind == "ap" else 0.0
            pts.append((x, y, z))
            nd = np.min(np.abs(nails_y - y)) if len(nails_y) else 1.0
            st = 0.0
            if kind == "up" and z < 3.76:
                st = max(0.0, 1.0 - nd / 0.01) * (0.4 + 0.6 * (3.76 - z) / 0.16)
            streak.append(st)
            rust.append(min(1.0, 0.35 + (0.4 if kind == "ap" and val > apron * 0.6 else 0.0)))
    obj = _grid_object(B, PREFIX + "flashing_east", pts, len(ys), len(prof),
                       {"rust": rust, "streak": streak, "crest": [0.5] * len(pts), "dust": [0.0] * len(pts),
                        "srust": [0.5] * len(pts)}, [B.cap_mats["R1"], B.underside])
    # upstand must face -X (outwards), apron up: orient by majority of the apron faces
    mesh = obj.data
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bm.normal_update()
    score = sum((f.normal.z if f.calc_center_median().x < band_x - 0.01 else -f.normal.x) for f in bm.faces)
    if score < 0:
        bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    bm.to_mesh(mesh)
    bm.free()
    hs.shade_smooth_by_angle(obj, 50.0)
    for y in nails_y:
        B.nails.append((Vector((band_x - CAP_T, y, 3.76)), Vector((-1, 0, 0)), "R1"))


def build_patches(B, sheets_by_plane, frames):
    """The tar patch on the main front (column 4, lower row) and the flattened-can tin patch on the
    east lean-to, both following the sheets they cover."""
    spec = L.SHEET_SPECIALS["main_front"]["tar_patch"]
    sh = next(s for s in sheets_by_plane["main_front"] if s.col == spec["column"] and s.row == spec["row"] - 1 and not s.patch)
    frame = frames["main_front"]
    w, h = spec["size"]
    uc = (sh.lo + sh.hi) / 2 + 0.05
    sc = (sh.s0 + sh.s1) / 2 + 0.1
    r = tb.rng("tar")
    us = np.linspace(uc - w / 2 - 0.03, uc + w / 2 + 0.03, int((w + 0.06) / 0.006) + 1)
    ss = np.linspace(sc - h / 2 - 0.03, sc + h / 2 + 0.03, int((h + 0.06) / 0.012) + 1)
    U, S = np.meshgrid(us, ss, indexing="xy")
    U, S = U.ravel(), S.ravel()
    base = sheet_height(sh, U, S) + T
    crest_top = D + T
    # tar fills the valleys part-way and thins out at its ragged rim
    ang = np.arctan2((S - sc) / h, (U - uc) / w)
    rad = np.hypot((U - uc) / (w / 2), (S - sc) / (h / 2))
    rim = 1.0 + 0.18 * np.sin(ang * 3 + 1.0) + 0.1 * np.sin(ang * 7 + 2.0)
    inside = np.clip((rim - rad) / 0.15, 0.0, 1.0)
    H = np.maximum(base + 0.0015, crest_top - 0.006 * inside) * inside + (base - 0.002) * (1 - inside)
    H = np.maximum(H, base + 0.0004 * inside - 0.002 * (1 - inside))
    pts = frame.world(U, S, H)
    for p in pts:
        p[2] += tb.roof_deform_dz(p[0], p[1], p[2], "main")
    faces, n_u = [], len(us)
    keep = inside.reshape(len(ss), n_u)
    for j in range(len(ss) - 1):
        for i in range(n_u - 1):
            if min(keep[j, i], keep[j, i + 1], keep[j + 1, i], keep[j + 1, i + 1]) > 0.02:
                a = j * n_u + i
                faces.append((a, a + 1, a + 1 + n_u, a + n_u))
    mesh = bpy.data.meshes.new(PREFIX + "tar_patch")
    mesh.from_pydata([tuple(p) for p in pts], [], faces)
    mesh.update()
    bm = bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.delete(bm, geom=[v for v in bm.verts if not v.link_faces], context="VERTS")
    bm.normal_update()
    if sum(f.normal.dot(frame.n) for f in bm.faces) < 0:
        bmesh.ops.reverse_faces(bm, faces=bm.faces[:])
    bm.to_mesh(mesh)
    bm.free()
    mesh.materials.append(B.tar)
    obj = bpy.data.objects.new(PREFIX + "tar_patch", mesh)
    B.coll.objects.link(obj)
    hs.shade_smooth_by_angle(obj, 80.0)
    B.objects.append(obj)
    # tin patch: a flattened oil can nailed over a hole on the east lean-to
    spec = L.SHEET_SPECIALS["east_leanto"]["tin_patch"]
    (px, py), (pw, ph) = spec["at"], spec["size"]
    frame = frames["east_leanto"]
    sh = next(s for s in sheets_by_plane["east_leanto"] if s.lo < py < s.hi and not s.patch)
    s_c = (-px - L.FACE_OUT_X) / math.cos(math.radians(L.LEANTO_PITCH))
    us = np.linspace(py - pw / 2, py + pw / 2, int(pw / 0.006) + 1)
    ss = np.linspace(s_c - ph / 2, s_c + ph / 2, 16)
    U, S = np.meshgrid(us, ss, indexing="xy")
    U, S = U.ravel(), S.ravel()
    crest = sheet_height(sh, U, S) + T
    H = np.maximum(crest, D + T - 0.004) + 0.0012 + 0.002 * np.sin(U * 40.0) * np.sin(S * 23.0)
    pts = frame.world(U, S, H)
    for p in pts:
        p[2] += tb.roof_deform_dz(p[0], p[1], p[2], "leanto")
    edge_u = np.minimum(U - us[0], us[-1] - U)
    edge_s = np.minimum(S - ss[0], ss[-1] - S)
    obj = _grid_object(B, PREFIX + "tin_patch", pts, len(us), len(ss),
                       {"rust": np.clip(1.0 - np.minimum(edge_u, edge_s) / 0.03, 0, 1) * 0.8,
                        "crest": [0.5] * len(pts), "streak": [0.0] * len(pts), "dust": [0.0] * len(pts),
                        "srust": [0.6] * len(pts)}, [B.tin, B.underside], thickness=0.0006)
    _fix_up_normals(obj)
    for du, ds in ((-1, -1), (1, -1), (1, 1), (-1, 1), (0, -1), (0, 1)):
        u = py + du * (pw / 2 - 0.015)
        s = s_c + ds * (ph / 2 - 0.015)
        h = max(float(sheet_height(sh, np.array([u]), np.array([s]))[0]) + T, D + T - 0.004) + 0.0018
        p = frame.world([u], [s], [h])[0]
        p[2] += tb.roof_deform_dz(p[0], p[1], p[2], "leanto")
        B.nails.append((Vector(p), frame.n, "R2"))


# ------------------------------------------------------------------------------------ roof nails
def build_nails(B):
    """All roofing nails with their 25 mm washers, three finishes, one object each."""
    groups = {"zinc": [], "rusty": [], "rust": []}
    r = tb.rng("roofnails")
    for p, n, state in B.nails:
        if state in ("G1",):
            key = "zinc" if r.random() < 0.7 else "rusty"
        elif state == "G2":
            key = "zinc" if r.random() < 0.35 else "rusty"
        else:
            key = "rust" if r.random() < 0.7 else "rusty"
        groups[key].append((p, n))
    mats = {"zinc": tb.metal_material("hs_rf_nail_zinc", (0.5, 0.51, 0.5), 0.45, rust=0.15),
            "rusty": tb.metal_material("hs_rf_nail_rusty", (0.35, 0.33, 0.3), 0.6, rust=0.55),
            "rust": tb.metal_material("hs_rf_nail_rust", (0.2, 0.15, 0.12), 0.8, metallic=0.3, rust=0.9)}
    for key, items in groups.items():
        if not items:
            continue
        bm = bmesh.new()
        for p, n in items:
            n = Vector(n).normalized()
            tilt = r.uniform(0, 6)
            _washer(bm, p, n, 0.0125, tilt)
            tb._disc(bm, p + n * 0.0012, n, 0.0048, 0.0012, 8, dome=0.0016)
        obj = hs.object_from_bmesh(getattr(B, "prefix", PREFIX) + "nails_" + key, bm, B.coll, smooth_angle_deg=60)
        obj.data.materials.append(mats[key])
        B.objects.append(obj)


def _washer(bm, loc, nor, radius, tilt_deg):
    """A domed roofing washer (lead / zinc): a low cone 2 mm thick."""
    u, v, n = tb._basis(nor)
    if tilt_deg:
        n = (n + u * math.tan(math.radians(tilt_deg))).normalized()
    segs = 10
    base = Vector(loc) - n * 0.0006
    ring = [bm.verts.new(base + (u * math.cos(2 * math.pi * k / segs) + v * math.sin(2 * math.pi * k / segs)) * radius)
            for k in range(segs)]
    rim = [bm.verts.new(base + (u * math.cos(2 * math.pi * k / segs) + v * math.sin(2 * math.pi * k / segs)) * radius * 0.92
                        + n * 0.0009) for k in range(segs)]
    mid = [bm.verts.new(base + (u * math.cos(2 * math.pi * k / segs) + v * math.sin(2 * math.pi * k / segs)) * radius * 0.45
                        + n * 0.0019) for k in range(segs)]
    c = bm.verts.new(base + n * 0.0021)
    bm.faces.new(list(reversed(ring)))
    for k in range(segs):
        j = (k + 1) % segs
        bm.faces.new((ring[k], ring[j], rim[j], rim[k]))
        bm.faces.new((rim[k], rim[j], mid[j], mid[k]))
        bm.faces.new((mid[k], mid[j], c))


# ------------------------------------------------------------------------------------- materials
_MATS = {}


def _attr(g, name):
    return hs.mask_attribute(g, name)


STATE_LOOK = {
    # base set, tint (linear multiplier), roughness, metallic. Rust tints are set so the sheets land
    # on the art-bible values AS RENDERED at the hero exposure (about half the flat-view albedo).
    "G1": ("metal.corrugated_galvanised", (0.80, 0.84, 0.96), 0.56, 1.0),
    "G2": ("metal.corrugated_galvanised", (0.54, 0.555, 0.61), 0.64, 1.0),
    "R1": ("rust_coarse_01", (1.16, 1.12, 0.86), 0.86, 0.0),
    "R2": ("rusty_metal_05", (0.47, 0.36, 0.37), 0.92, 0.0),
    "PX": ("rusty_painted_metal", (0.8, 0.78, 0.84), 0.78, 0.0),
}


def _scale(g, col, k):
    return g.vmath("SCALE", col, scale=k)


def sheet_material(state, name=None):
    """Top-face material of a sheet in ``state`` (ART_DIRECTION 3.9), layered by the sheet's
    attributes: base state with two-scale mottling (5-30 cm), darker old rust in the valleys and at
    laps / edges, dusty crests, surviving zinc islands on R1, down-slope streaks, rust advancing from
    ends / laps / nails through a ragged band with pitting freckles ahead of the front, a thin red
    dust film in the valleys (strongest on the lean-tos), per-sheet tint and texture offset."""
    name = name or "hs_roof_sheet_" + state
    if name in _MATS:
        return _MATS[name]
    src, tint, rough, metal = STATE_LOOK[state]
    mat, g = hs.new_material(name)
    base = hs.pbr_layer(g, src, projection="box", space="object", random_offset=1.0, random_flip=True,
                        random_tint=(0.01, 0.12, 0.16), normal_strength=0.0, use_height=False, tint=tint,
                        roughness_scale=0.0, roughness_offset=rough, metallic=metal if metal == 0.0 else None,
                        tile_scale=1.0)
    if metal == 1.0:
        base.metallic = 1.0
    rusty = state in ("R1", "R2", "PX")
    crest = _attr(g, "crest")
    valley = g.math("SUBTRACT", 1.0, crest)
    edge = _attr(g, "rust")
    mott = hs.mask_noise(g, scale_m=0.3, threshold=0.5, softness=0.4, space="object", per_object=True, seed=1)
    mid = hs.mask_noise(g, scale_m=0.07, threshold=0.5, softness=0.4, space="object", per_object=True, seed=11)
    fine = hs.mask_noise(g, scale_m=0.02, threshold=0.5, softness=0.3, space="object", per_object=True, seed=2)
    micro = hs.mask_noise(g, scale_m=0.005, threshold=0.5, softness=0.35, space="object", per_object=True, seed=12)
    col, rgh, met = base.color, base.roughness, base.metallic
    # two-scale value mottling: real swings on rust, gentle on zinc
    mv = g.math("ADD", g.math("MULTIPLY", mott, 0.6), g.math("MULTIPLY", mid, 0.4))
    col = _scale(g, col, g.map_range(mv, 0.3, 0.7, 0.52, 1.42) if rusty else g.map_range(mv, 0.0, 1.0, 0.86, 1.1))
    # down-slope streaks (object X across the corrugation, Y down the slope)
    tc = g.node("ShaderNodeTexCoord").outputs["Object"]
    rnd = g.node("ShaderNodeObjectInfo").outputs["Random"]
    sn = g.node("ShaderNodeTexNoise", noise_dimensions="4D")
    g.link(g.vmath("MULTIPLY", tc, (28.0, 0.9, 1.0)), sn.inputs["Vector"])
    g.link(g.math("MULTIPLY", rnd, 30.0), sn.inputs["W"])
    sn.inputs["Scale"].default_value = 1.0
    sn.inputs["Detail"].default_value = 3.0
    sfac = hs.socket(sn.outputs, "Fac")
    if state == "G1":
        bloom = hs.mask_noise(g, scale_m=0.25, threshold=0.55, softness=0.2, space="object", per_object=True, seed=3)
        bloom = g.math("MULTIPLY", bloom, g.math("ADD", g.map_range(fine, 0.0, 1.0, 0.25, 0.7), g.math("MULTIPLY", valley, 0.25)), clamp=True)
        col = g.mix(bloom, col, (0.42, 0.44, 0.44, 1.0), "RGBA")
        rgh = g.mix(bloom, rgh, 0.75, "FLOAT")
        met = g.mix(hs.mask_levels(g, bloom, 0.35, 0.6), met, 0.0, "FLOAT")
    if state == "G2":
        wear = g.math("MULTIPLY", hs.mask_levels(g, crest, 0.6, 0.95), g.map_range(mott, 0.0, 1.0, 0.3, 1.0))
        col = g.mix(wear, col, (0.13, 0.11, 0.09, 1.0), "RGBA")
        rgh = g.mix(wear, rgh, 0.74, "FLOAT")
        oxide = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.2, threshold=0.6, softness=0.2, space="object", per_object=True, seed=13),
                       g.math("MULTIPLY", valley, 0.6))
        col = g.mix(oxide, col, (0.34, 0.35, 0.35, 1.0), "RGBA")
        met = g.mix(oxide, met, 0.2, "FLOAT")
        frk = hs.mask_noise(g, scale_m=0.006, threshold=0.66, softness=0.02, space="object", per_object=True, seed=4)
        frk = g.math("MULTIPLY", frk, hs.mask_noise(g, scale_m=0.3, threshold=0.45, softness=0.2, space="object", per_object=True, seed=5))
        col = g.mix(frk, col, (0.1, 0.035, 0.012, 1.0), "RGBA")
        rgh = g.mix(frk, rgh, 0.85, "FLOAT")
        met = g.mix(frk, met, 0.0, "FLOAT")
    if rusty:
        runs = hs.pbr_layer(g, "rusty_corrugated_iron", projection="box", space="object", random_offset=1.0, seed=8,
                            normal_strength=0.0, use_height=False, use_ao=False)
        lum = g.node("ShaderNodeRGBToBW")
        g.link(runs.color, lum.inputs["Color"])
        k = g.map_range(lum.outputs["Val"], 0.0, 0.09, 0.6, 1.35)
        col = g.mix(0.6, col, _scale(g, col, k), "RGBA")
        # dark and light runs down the slope
        dark_run = g.map_range(sfac, 0.56, 0.68, 0.0, 1.0)
        light_run = g.map_range(sfac, 0.42, 0.32, 0.0, 1.0)
        col = g.mix(g.math("MULTIPLY", dark_run, 0.7), col, _scale(g, col, 0.45), "RGBA")
        col = g.mix(g.math("MULTIPLY", light_run, 0.35), col, _scale(g, col, 1.3), "RGBA")
        # older, darker, browner rust in the valleys and at laps / ends / edges
        old = g.math("ADD", g.math("MULTIPLY", valley, 0.5), g.math("MULTIPLY", edge, 1.1), clamp=True)
        old = g.math("MULTIPLY", old, g.map_range(mid, 0.0, 1.0, 0.6, 1.0))
        col = g.mix(old, col, g.mix(1.0, col, (0.5, 0.52, 0.6, 1.0), "RGBA", blend="MULTIPLY"), "RGBA")
        rgh = g.mix(old, rgh, 0.95, "FLOAT")
        # lighter, dusty orange on the crests
        cr = g.math("MULTIPLY", hs.mask_levels(g, crest, 0.7, 1.0), g.map_range(fine, 0.0, 1.0, 0.25, 0.55))
        col = g.mix(cr, col, (0.2, 0.1, 0.055, 1.0), "RGBA")
    if state == "R1":
        # ragged islands of surviving zinc, pitted at their edges
        isl = g.math("ADD", g.math("MULTIPLY", mott, 0.55),
                     g.math("ADD", g.math("MULTIPLY", mid, 0.3), g.math("MULTIPLY", micro, 0.15)))
        isl = g.math("SUBTRACT", isl, g.math("MULTIPLY", edge, 0.6))
        zi = hs.mask_levels(g, isl, 0.6, 0.63)
        halo = g.math("SUBTRACT", hs.mask_levels(g, isl, 0.54, 0.6), zi, clamp=True)
        zinc = hs.mask_noise(g, scale_m=0.1, threshold=0.5, softness=0.4, space="object", per_object=True, seed=14)
        zinc_col = g.mix(zinc, (0.17, 0.175, 0.18, 1.0), (0.27, 0.28, 0.285, 1.0), "RGBA")
        col = g.mix(g.math("MULTIPLY", halo, 0.7), col, _scale(g, col, 0.55), "RGBA")
        pits = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.004, threshold=0.6, softness=0.04, space="object", per_object=True, seed=15), zi)
        zi_c = g.math("SUBTRACT", zi, g.math("MULTIPLY", pits, 0.9), clamp=True)
        col = g.mix(zi_c, col, zinc_col, "RGBA")
        rgh = g.mix(zi_c, rgh, 0.62, "FLOAT")
        met = g.mix(zi_c, met, 0.75, "FLOAT")
    if state == "PX":
        chalk = g.math("MULTIPLY", mott, 0.3)
        col = g.mix(chalk, col, (0.16, 0.095, 0.08, 1.0), "RGBA")
        brk = g.math("MULTIPLY", hs.mask_levels(g, crest, 0.7, 1.0), fine)
        col = g.mix(hs.mask_levels(g, brk, 0.35, 0.6), col, (0.1, 0.032, 0.012, 1.0), "RGBA")
    # rust advancing from ends, laps and nails: ragged front, transition stain and pitting ahead of it
    rust_layer = hs.pbr_layer(g, "rust_coarse_01", projection="box", space="object", random_offset=1.0, seed=7,
                              normal_strength=0.6, use_height=False, tint=(1.0, 0.95, 0.85) if state != "R2" else (0.5, 0.4, 0.4))
    rn = g.math("ADD", g.math("MULTIPLY", mid, 0.5), g.math("ADD", g.math("MULTIPLY", fine, 0.3), g.math("MULTIPLY", micro, 0.2)))
    ra = g.math("ADD", edge, g.math("MULTIPLY", g.math("SUBTRACT", rn, 0.5), 1.0))
    rm = hs.mask_levels(g, ra, 0.44, 0.5)
    band = g.math("SUBTRACT", hs.mask_levels(g, ra, 0.22, 0.44), rm, clamp=True)
    rust_col = _scale(g, rust_layer.color, g.map_range(mv, 0.15, 0.85, 0.65, 1.3))
    rust_col = g.mix(hs.mask_levels(g, edge, 0.5, 1.0), rust_col, _scale(g, rust_col, 0.55), "RGBA")
    col = g.mix(g.math("MULTIPLY", band, 0.45), col, g.mix(1.0, col, (0.62, 0.5, 0.42, 1.0), "RGBA", blend="MULTIPLY"), "RGBA")
    rgh = g.mix(band, rgh, 0.72, "FLOAT")
    met = g.mix(g.math("MULTIPLY", band, 0.5), met, 0.0, "FLOAT")
    frk = g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.004, threshold=0.62, softness=0.04, space="object", per_object=True, seed=16),
                 g.math("MULTIPLY", band, 1.6), clamp=True)
    rm = g.math("MAXIMUM", rm, frk)
    col = g.mix(rm, col, rust_col, "RGBA")
    rgh = g.mix(rm, rgh, 0.88, "FLOAT")
    met = g.mix(rm, met, 0.0, "FLOAT")
    # nail / lap runs down the valleys
    nz = g.node("ShaderNodeTexNoise", noise_dimensions="3D")
    g.link(g.vmath("MULTIPLY", tc, (60.0, 2.0, 1.0)), nz.inputs["Vector"])
    nz.inputs["Scale"].default_value = 1.0
    sm = g.math("MULTIPLY", _attr(g, "streak"), g.map_range(hs.socket(nz.outputs, "Fac"), 0.35, 0.65, 0.25, 1.0), clamp=True)
    streak_col = (0.16, 0.055, 0.016, 1.0) if state in ("G1", "G2") else (0.04, 0.016, 0.008, 1.0)
    col = g.mix(g.math("MULTIPLY", sm, 0.85), col, streak_col, "RGBA")
    met = g.mix(hs.mask_levels(g, sm, 0.4, 0.6), met, 0.0, "FLOAT")
    rgh = g.mix(sm, rgh, 0.8, "FLOAT")
    # thin red dust film settled in the valleys (attribute strongest on the lean-tos) plus a faint
    # all-over red cast that ties the roof to the ground
    dust_col = (0.25, 0.115, 0.06, 1.0)
    dm = g.math("MULTIPLY", _attr(g, "dust"), g.map_range(mv, 0.0, 1.0, 0.25, 1.1), clamp=True)
    dm = g.math("MULTIPLY", dm, g.map_range(micro, 0.0, 1.0, 0.6, 1.0))
    col = g.mix(g.math("ADD", g.math("MULTIPLY", dm, 0.8), 0.06), col, dust_col, "RGBA")
    rgh = g.mix(dm, rgh, 0.95, "FLOAT")
    met = g.mix(hs.mask_levels(g, dm, 0.25, 0.5), met, 0.0, "FLOAT")
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.15
    bump.inputs["Distance"].default_value = 0.0005
    g.link(g.math("ADD", fine, g.math("ADD", g.math("MULTIPLY", rm, 0.5), g.math("MULTIPLY", micro, 0.3))), bump.inputs["Height"])
    if rust_layer.normal is not None:
        nrm = g.vmath("NORMALIZE", g.mix(rm, bump.outputs["Normal"], rust_layer.normal, "VECTOR"))
    else:
        nrm = bump.outputs["Normal"]
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, metallic=met, normal=nrm), displacement="bump")
    _MATS[name] = mat
    return mat


def drum_material():
    """The ridge length beaten from a drum: heavy rust with traces of blue paint on 10 %."""
    name = "hs_roof_drum_strip"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    rust = hs.pbr_layer(g, "rusty_metal_05", projection="box", space="object", random_offset=1.0, normal_strength=0.8,
                        use_height=False, tint=(0.9, 0.66, 0.66), roughness_offset=0.1)
    paint = hs.mask_noise(g, scale_m=0.08, threshold=0.72, softness=0.03, space="object", seed=11)
    rust.color = g.mix(paint, rust.color, (0.012, 0.075, 0.24, 1.0), "RGBA")
    rust.roughness = g.mix(paint, rust.roughness, 0.55, "FLOAT")
    hs.finish_material(mat, g, rust)
    _MATS[name] = mat
    return mat


def underside_material():
    """Sheet undersides: dull zinc with white-rust blotches, the sheet's own rust (``srust``,
    ``rust``), soot inside the house and above D1, cobweb-grey dust in the corners."""
    name = "hs_roof_underside"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    base = hs.pbr_layer(g, "metal.corrugated_galvanised", projection="box", space="object", random_offset=1.0,
                        normal_strength=0.0, use_height=False, tint=(0.6, 0.57, 0.58), roughness_scale=0.0,
                        roughness_offset=0.6)
    col, rgh, met = base.color, base.roughness, 1.0
    blot = hs.mask_noise(g, scale_m=0.18, threshold=0.58, softness=0.1, space="object", per_object=True, seed=21)
    col = g.mix(blot, col, (0.5, 0.52, 0.5, 1.0), "RGBA")
    rgh = g.mix(blot, rgh, 0.85, "FLOAT")
    met = g.mix(hs.mask_levels(g, blot, 0.45, 0.55), met, 0.0, "FLOAT")
    rust_amt = g.math("ADD", g.math("MULTIPLY", _attr(g, "srust"), 0.75), g.math("MULTIPLY", _attr(g, "rust"), 0.6))
    rn = hs.mask_noise(g, scale_m=0.12, threshold=0.5, softness=0.25, space="object", per_object=True, seed=22)
    rm = hs.mask_levels(g, g.math("SUBTRACT", g.math("ADD", rust_amt, g.math("MULTIPLY", rn, 0.5)), 0.5), 0.3, 0.45)
    col = g.mix(rm, col, (0.16, 0.06, 0.02, 1.0), "RGBA")
    rgh = g.mix(rm, rgh, 0.88, "FLOAT")
    met = g.mix(rm, met, 0.0, "FLOAT")
    pos = g.node("ShaderNodeNewGeometry").outputs["Position"]
    x, y, z = g.separate_xyz(pos)
    inside = g.math("MULTIPLY", g.map_range(g.math("ABSOLUTE", x), L.FACE_OUT_X - 0.1, L.FACE_OUT_X + 0.1, 1.0, 0.0),
                    g.map_range(g.math("ABSOLUTE", y), L.FACE_OUT_Y - 0.1, L.FACE_OUT_Y + 0.1, 1.0, 0.0))
    door = g.math("MULTIPLY", g.map_range(g.math("ABSOLUTE", g.math("SUBTRACT", x, tb.DOOR_XY[0])), 0.3, 1.2, 1.0, 0.0),
                  g.map_range(y, -3.3, -2.3, 0.0, 1.0))
    soot = g.math("MULTIPLY", g.math("MAXIMUM", g.math("MULTIPLY", inside, 0.8), g.math("MULTIPLY", door, 0.85)),
                  g.map_range(rn, 0.0, 1.0, 0.6, 1.0))
    col = g.mix(soot, col, (0.05, 0.038, 0.028, 1.0), "RGBA")
    rgh = g.mix(soot, rgh, 0.85, "FLOAT")
    met = g.mix(hs.mask_levels(g, soot, 0.4, 0.6), met, 0.0, "FLOAT")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, metallic=met), displacement="bump")
    _MATS[name] = mat
    return mat


def tar_material():
    """Roofing tar: near-black (#2a2826), glossy where fresh, dusty and crazed elsewhere."""
    name = "hs_roof_tar"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    dust = hs.mask_noise(g, scale_m=0.05, threshold=0.5, softness=0.25, space="object", seed=31)
    col = g.mix(g.math("MULTIPLY", dust, 0.45), (0.022, 0.02, 0.019, 1.0), (0.2, 0.12, 0.07, 1.0), "RGBA")
    rgh = g.map_range(dust, 0.0, 1.0, 0.3, 0.8)
    bump = g.node("ShaderNodeBump")
    bump.inputs["Strength"].default_value = 0.3
    g.link(hs.mask_noise(g, scale_m=0.01, threshold=0.5, softness=0.3, space="object", seed=32), bump.inputs["Height"])
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=rgh, metallic=0.0, normal=bump.outputs["Normal"]))
    _MATS[name] = mat
    return mat


def tin_material():
    """A flattened oil can: faded yellow paint (no lettering), rust at its edges and nails."""
    name = "hs_roof_tin"
    if name in _MATS:
        return _MATS[name]
    mat, g = hs.new_material(name)
    rust = hs.pbr_layer(g, "rust_coarse_01", projection="box", space="object", use_height=False, tint=(2.0, 1.6, 1.3))
    m = hs.mask_levels(g, g.math("ADD", _attr(g, "rust"), g.math("MULTIPLY", hs.mask_noise(g, scale_m=0.04, seed=33, space="object"), 0.5)), 0.6, 0.7)
    col = g.mix(m, (0.42, 0.33, 0.07, 1.0), rust.color, "RGBA")
    hs.finish_material(mat, g, hs.Layer(color=col, roughness=g.mix(m, 0.5, 0.88, "FLOAT"), metallic=0.0))
    _MATS[name] = mat
    return mat


# ------------------------------------------------------------------------------------------- build
class _Roof:
    """What build_sheet and the cap / nail builders need: collection, materials, collected nails."""

    def __init__(self, scene, collection_name=None):
        self.coll = hs.get_collection(collection_name, scene=scene) if collection_name else collection(scene)
        self.objects = []
        self.nails = []
        self.sheet_mats = {s: sheet_material(s) for s in STATE_LOOK}
        self.cap_mats = {"G2": sheet_material("G2", "hs_roof_cap_G2"), "R1": sheet_material("R1", "hs_roof_cap_R1"),
                         "drum": drum_material()}
        self.underside = underside_material()
        self.tar = tar_material()
        self.tin = tin_material()


def build(scene=None) -> list:
    """Build every sheet, the caps, flashing, patches and roofing nails. Returns the objects (all in
    the collection ``hs_roof``)."""
    _MATS.clear()
    B = _Roof(scene)
    sheets_by_plane, frames = {}, {}
    for name, plane in L.roof_planes().items():
        frame = PlaneFrame(plane)
        _p, sheets = plan_sheets(name)
        frames[name] = frame
        sheets_by_plane[name] = sheets
        for sh in sheets:
            build_sheet(B, plane, frame, sh, sheets)
    build_ridge_cap(B)
    build_hip_cap(B)
    build_flashing(B)
    build_patches(B, sheets_by_plane, frames)
    build_nails(B)
    return B.objects


if __name__ == "__main__":
    import time
    t0 = time.time()
    hs.reset_scene()
    objs = build()
    nv = sum(len(o.data.vertices) for o in objs)
    print("roof: %d objects, %d base vertices, %.1f s" % (len(objs), nv, time.time() - t0))
