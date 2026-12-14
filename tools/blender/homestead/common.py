"""Shared Blender 5.3 / Cycles pipeline library for the homestead look-dev.

Everything the modelling, texturing and lighting modules build on: asset lookup (Poly Haven cache +
``assets.json``), Cycles and colour-management setup, HDRI / sun / physical-sky worlds, PBR materials with
box (triplanar) projection and true displacement, material layering masks, mesh helpers (bevelled boards,
headless modifier apply, joins, smooth-by-angle, attributes), Geometry-Nodes scattering, cameras,
compositor post, ``render()``, ``save_blend()`` and a look-dev turntable stage.

Rules of the house
    * Units are metres, Z up; the house front faces -Y, +X is to the right (see BRIEF.md).
    * Import-safe: importing this module does no work and touches no scene. ``import bpy`` happens at
      import, nothing else.
    * Written against and tested with the ``bpy`` 5.3.1 pip module, headless, Cycles CPU. API names that
      changed in Blender 5.x are noted where they are used; PIPELINE_NOTES.md has the long list.
    * Threads: every render uses ``HOMESTEAD_THREADS`` CPU threads (environment variable, default 2,
      the machine is shared).
    * Deterministic: anything random takes a ``seed``.

Azimuth convention (same as fetch_assets.py): the azimuth of a direction is ``atan2(y, x)`` in degrees,
so 0 = +X, 90 = +Y, 180 = -X, -90 = -Y. Sun directions always point *from the scene towards the sun*.

Typical use::

    import common as hs
    scene = hs.reset_scene()
    hs.setup_cycles(scene, "preview")
    light = hs.setup_world_hdri(scene, "late_afternoon_clear", sun_azimuth_deg=hs.SUN_AZIMUTH_DEG, sun_lamp=True,
                                sun_elevation_deg=hs.SUN_ELEVATION_DEG)
    hs.setup_color(scene, exposure=light["exposure_ev"] + hs.EXPOSURE_BIAS_EV, white_balance_k=hs.WHITE_BALANCE_K)
    wall = hs.make_box("wall", (6.0, 0.3, 2.5), anchor=(0, 0, -1), bevel=0.01, max_edge_m=0.5, warp=0.005, seed=1)
    wall.data.materials.append(hs.pbr_material("plaster", "walls.plaster_cracked_flaking", displacement="both"))
    hs.add_adaptive_subdivision(wall, edge_length_m=0.005)
    hs.add_camera(scene, (4, -7, 1.6), target=(0, 0, 1.2), focal_mm=35)
    hs.setup_post(scene)
    hs.render(scene, "/path/to/wall.png")
"""

import json
import math
import os
import random
import re
import time

import bpy
import bmesh
from mathutils import Euler, Matrix, Vector, noise as mnoise

# ----------------------------------------------------------------------------------------- constants

HERE = os.path.dirname(os.path.abspath(__file__))
MANIFEST_PATH = os.path.join(HERE, "assets.json")
CACHE_ROOT = os.path.join(HERE, ".cache", "polyhaven")
ASSET_KINDS = ("textures", "hdris", "models")

THREADS_ENV = "HOMESTEAD_THREADS"  # CPU threads per render
DEFAULT_THREADS = 2  # the machine has 4 cores and is shared by two agents
CACHE_ENV = "HOMESTEAD_CACHE"  # extra cache roots, os.pathsep separated, searched before CACHE_ROOT
TEXTURE_RES_ENV = "HOMESTEAD_TEXTURE_RES"  # "2k", "4k" ... or "best" (default: highest on disk up to 4k)

# Resolution preference when the caller does not ask for one: 4k if it was fetched, else 2k, else smaller.
RES_ORDER_BEST = ("4k", "2k", "1k", "8k", "16k")

# Poly Haven file-name tokens -> our map names. Files are "<id>_<token>_<res>.<ext>".
MAP_TOKENS = (
    ("diffuse", ("diff", "diffuse", "col", "color", "albedo", "basecolor")),
    ("normal_gl", ("nor_gl", "normal_gl", "nor")),
    ("normal_dx", ("nor_dx", "normal_dx")),
    ("roughness", ("rough", "roughness")),
    ("displacement", ("disp", "displacement", "height")),
    ("ao", ("ao",)),
    ("arm", ("arm",)),
    ("metalness", ("metal", "metallic", "metalness")),
    ("mask", ("mask", "opacity", "alpha")),
)
# Float maps prefer exr (no banding), colour-like 8-bit maps prefer jpg.
EXT_ORDER_FLOAT = ("exr", "png", "tif", "jpg")
EXT_ORDER_8BIT = ("jpg", "png", "exr")
FLOAT_MAPS = ("normal_gl", "normal_dx", "displacement")
SRGB_MAPS = ("diffuse",)

DEFAULT_TILE_M = (2.0, 2.0)  # used when a set has no tile size in the manifest
DEFAULT_DISPLACEMENT_SCALE_M = 0.01  # used when the manifest has no measured value
DEFAULT_DISPLACEMENT_MID = 0.5

SUN_ANGULAR_DIAMETER_DEG = 0.533  # the real sun
# The project's sun, from ART_DIRECTION.md section 5.1: unit vector to the sun (0.441, -0.765, 0.469),
# i.e. 30 degrees west of the front wall's normal and 28 degrees up. Used as the default of the sun,
# sky and look-dev helpers so a preview is lit like the hero frame.
SUN_AZIMUTH_DEG = -60.0
SUN_ELEVATION_DEG = 28.0
# The project's grade on top of the metered exposure (the ``exposure_ev`` the world helpers return, at
# which an 18 % card renders as 18 % scene-linear). Measured on a sunlit earth-render wall and red-dirt
# ground through AgX "Medium High Contrast": +1.0 stop puts the ground on the art bible's patch (#af7b52
# against #b77c4c) and the wall a quarter of a stop under (#c6976a against #d49a62) with nothing clipped.
# ART_DIRECTION.md section 5 sets the white balance. The lighting artist owns both numbers.
EXPOSURE_BIAS_EV = 1.0
WHITE_BALANCE_K = 5600.0
STAGE_COLLECTION = "hs_lookdev_stage"

# Render presets. ``samples`` is the maximum; adaptive sampling stops pixels early at ``threshold``.
# Timings for these on the look-dev machine are in PIPELINE_NOTES.md.
QUALITY_PRESETS = {
    "draft": dict(samples=24, threshold=0.1, min_samples=8, denoise_quality="FAST", prefilter="FAST",
                  max_bounces=6, diffuse=3, glossy=3, transmission=4, transparent=12),
    "preview": dict(samples=64, threshold=0.05, min_samples=16, denoise_quality="HIGH", prefilter="ACCURATE",
                    max_bounces=8, diffuse=4, glossy=4, transmission=6, transparent=16),
    "final": dict(samples=256, threshold=0.015, min_samples=32, denoise_quality="HIGH", prefilter="ACCURATE",
                  max_bounces=10, diffuse=5, glossy=4, transmission=8, transparent=24),
    "hero": dict(samples=512, threshold=0.008, min_samples=64, denoise_quality="HIGH", prefilter="ACCURATE",
                 max_bounces=12, diffuse=6, glossy=6, transmission=8, transparent=32),
}


# --------------------------------------------------------------------------------------------- small utils


def thread_count():
    """CPU threads every render may use: ``$HOMESTEAD_THREADS`` or 2."""
    try:
        return max(1, int(os.environ.get(THREADS_ENV, DEFAULT_THREADS)))
    except ValueError:
        return DEFAULT_THREADS


def peak_memory_mb():
    """Peak resident memory of this process so far, in MiB (Linux ``ru_maxrss``)."""
    import resource

    return resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024.0


def direction_from_angles(azimuth_deg, elevation_deg):
    """Unit vector for an azimuth ``atan2(y, x)`` and an elevation above the horizon, both in degrees."""
    az, el = math.radians(azimuth_deg), math.radians(elevation_deg)
    return Vector((math.cos(az) * math.cos(el), math.sin(az) * math.cos(el), math.sin(el)))


def angles_from_direction(direction):
    """``(azimuth_deg, elevation_deg)`` of a direction vector (inverse of :func:`direction_from_angles`)."""
    d = Vector(direction).normalized()
    return math.degrees(math.atan2(d.y, d.x)), math.degrees(math.asin(max(-1.0, min(1.0, d.z))))


def _scene(scene=None):
    return scene if scene is not None else bpy.context.scene


class quiet_output:
    """Context manager silencing stdout (and optionally stderr) at the file-descriptor level.

    Blender's C++ side (Cycles progress, importers) writes straight to fd 1, so
    ``contextlib.redirect_stdout`` does not catch it. Python exceptions still propagate.
    """

    def __init__(self, stderr=False):
        self.fds = (1, 2) if stderr else (1,)
        self.saved = []

    def __enter__(self):
        import sys

        sys.stdout.flush()
        sys.stderr.flush()
        devnull = os.open(os.devnull, os.O_WRONLY)
        for fd in self.fds:
            self.saved.append((fd, os.dup(fd)))
            os.dup2(devnull, fd)
        os.close(devnull)
        return self

    def __exit__(self, *exc):
        import sys

        sys.stdout.flush()
        sys.stderr.flush()
        for fd, saved in self.saved:
            os.dup2(saved, fd)
            os.close(saved)
        self.saved = []
        return False


# -------------------------------------------------------------------------------------------- asset lookup

_manifest_cache = {}
_extra_cache_roots = []


def add_cache_root(path):
    """Search ``path`` (laid out like the Poly Haven cache) before the default cache. Used by tests."""
    path = os.path.abspath(path)
    if path not in _extra_cache_roots:
        _extra_cache_roots.insert(0, path)


def cache_roots():
    """Cache directories in search order: :func:`add_cache_root`, ``$HOMESTEAD_CACHE``, the repo cache."""
    roots = list(_extra_cache_roots)
    for p in os.environ.get(CACHE_ENV, "").split(os.pathsep):
        if p and os.path.abspath(p) not in roots:
            roots.append(os.path.abspath(p))
    if CACHE_ROOT not in roots:
        roots.append(CACHE_ROOT)
    return roots


def load_manifest(path=None, reload=False):
    """Parse ``assets.json`` (cached). Returns ``{}`` when the file does not exist yet."""
    path = path or MANIFEST_PATH
    if reload or path not in _manifest_cache:
        try:
            with open(path, "r", encoding="utf-8") as f:
                _manifest_cache[path] = json.load(f)
        except FileNotFoundError:
            _manifest_cache[path] = {}
    return _manifest_cache[path]


def iter_assets(manifest=None, alternates=True):
    """Yield ``(kind, role, entry)`` for every manifest entry (any dict with an ``"id"``).

    ``role`` is the dotted path of keys under the kind, e.g. ``"walls.earth_render"``; alternates listed
    in an entry's ``"alternates"`` are yielded with the role ``"<role>~alt"``.
    """
    manifest = load_manifest() if manifest is None else manifest

    def walk(kind, node, path):
        if not isinstance(node, dict):
            return
        if "id" in node:
            yield kind, ".".join(path), node
            if alternates:
                for alt in node.get("alternates", ()):
                    if isinstance(alt, dict) and "id" in alt:
                        yield kind, ".".join(path) + "~alt", alt
            return
        for key, child in node.items():
            if not key.startswith("_"):
                yield from walk(kind, child, path + [key])

    for kind in ASSET_KINDS:
        yield from walk(kind, manifest.get(kind, {}), [])


def find_asset(role_or_id, kind=None, manifest=None):
    """Resolve an asset name to ``(kind, role, entry)``.

    ``role_or_id`` may be a Poly Haven id (``"clay_plaster"``), a dotted role (``"walls.earth_render"``),
    a role with its kind (``"textures.walls.earth_render"``) or just the last part of a role
    (``"earth_render"``) when that is unambiguous. An id that is not in the manifest but exists in a cache
    directory resolves to an entry holding only ``{"id": ...}``. Raises ``KeyError`` otherwise.
    """
    name = str(role_or_id)
    loose = []
    for k, role, entry in iter_assets(manifest):
        if kind is not None and k != kind:
            continue
        if name in (entry["id"], role, "%s.%s" % (k, role)):
            return k, role, entry
        if role.split(".")[-1] == name:
            loose.append((k, role, entry))
    if len(loose) == 1:
        return loose[0]
    if len(loose) > 1:
        raise KeyError("%r is ambiguous: %s" % (name, ", ".join("%s.%s" % (k, r) for k, r, _ in loose)))
    for k in ASSET_KINDS if kind is None else (kind,):
        for root in cache_roots():
            if os.path.isdir(os.path.join(root, k, name)):
                return k, "", {"id": name}
    raise KeyError("no asset %r in %s or the cache" % (name, os.path.basename(MANIFEST_PATH)))


def _res_order(res=None):
    res = res or os.environ.get(TEXTURE_RES_ENV, "best")
    if res == "best":
        return RES_ORDER_BEST
    return (res,) + tuple(r for r in RES_ORDER_BEST if r != res)


def _scan_texture_dir(directory, asset_id):
    """``{map: {res: {ext: path}}}`` for the Poly Haven style files in ``directory``."""
    found = {}
    if not os.path.isdir(directory):
        return found
    token_to_map = {tok: name for name, toks in MAP_TOKENS for tok in toks}
    tokens = sorted(token_to_map, key=len, reverse=True)
    pat = re.compile(r"^%s_(%s)_(\d+k)\.([A-Za-z0-9]+)$" % (re.escape(asset_id), "|".join(tokens)), re.IGNORECASE)
    for fname in sorted(os.listdir(directory)):
        m = pat.match(fname)
        if m:
            name = token_to_map[m.group(1).lower()]
            found.setdefault(name, {}).setdefault(m.group(2).lower(), {})[m.group(3).lower()] = os.path.join(
                directory, fname)
    return found


class TextureSet:
    """A PBR texture set on disk.

    Attributes:
        id: Poly Haven id.
        maps: ``{"diffuse" | "normal_gl" | "roughness" | "displacement" | "ao" | "arm" | "metalness" |
            "mask": absolute path}`` (only the maps that exist).
        tile_size_m: ``(width, height)`` in metres covered by one repeat.
        displacement_scale_m: height in metres between displacement values 0 and 1. From the manifest's
            ``displacement_scale_m``, which verify_assets.py fitted so that the height map reproduces the
            slopes of the set's normal map (Poly Haven does not publish a physical scale).
        displacement_mid: displacement value that means "no offset": the manifest's
            ``displacement.mean``, so a displaced surface stays where it was modelled on average.
        displacement_reliable: False when the fit was poor (``displacement_fit.reliable``) or the manifest
            has no scale at all; then tune ``displacement_scale`` of :func:`pbr_layer` by eye.
        relief_m: typical peak-to-valley height in metres (1st to 99th percentile of the map times the
            scale), or ``None`` when unknown. A guide for dicing: the micro-polygon edge should be well
            below it.
        resolution: e.g. ``"2k"`` (of the diffuse map).
        entry: the manifest entry (``{"id": ...}`` if the set is not in the manifest).
    """

    def __init__(self, asset_id, maps, tile_size_m, displacement_scale_m, displacement_mid, resolution, entry,
                 displacement_reliable=True, relief_m=None):
        self.id = asset_id
        self.maps = maps
        self.tile_size_m = tuple(tile_size_m)
        self.displacement_scale_m = displacement_scale_m
        self.displacement_mid = displacement_mid
        self.displacement_reliable = displacement_reliable
        self.relief_m = relief_m
        self.resolution = resolution
        self.entry = entry

    def __repr__(self):
        return "TextureSet(%r, %s, tile=%s m, maps=%s)" % (
            self.id, self.resolution, self.tile_size_m, sorted(self.maps))


def texture_set(role_or_id, res=None):
    """Find the files of a PBR set: returns a :class:`TextureSet`.

    ``res`` is ``"1k"``/``"2k"``/``"4k"``... or ``None`` for ``$HOMESTEAD_TEXTURE_RES`` (default: the best
    on disk, 4k before 2k). A map missing at the wanted resolution falls back to the next one on disk.
    Works from the manifest when the set is listed there and from the directory listing
    ``textures/<id>/<id>_<map>_<res>.<ext>`` otherwise, so a set dropped into a cache directory by hand
    resolves too. A :class:`TextureSet` passed in is returned unchanged.
    """
    if isinstance(role_or_id, TextureSet):
        return role_or_id
    _kind, _role, entry = find_asset(role_or_id, kind="textures")
    asset_id = entry["id"]
    scanned = {}
    for root in reversed(cache_roots()):  # earlier roots win
        for name, by_res in _scan_texture_dir(os.path.join(root, "textures", asset_id), asset_id).items():
            for r, by_ext in by_res.items():
                scanned.setdefault(name, {}).setdefault(r, {}).update(by_ext)
    maps = {}
    resolution = None
    for name, by_res in scanned.items():
        ext_order = EXT_ORDER_FLOAT if name in FLOAT_MAPS else EXT_ORDER_8BIT
        for r in _res_order(res):
            if r in by_res:
                by_ext = by_res[r]
                ext = next((e for e in ext_order if e in by_ext), sorted(by_ext)[0])
                maps[name] = by_ext[ext]
                if name == "diffuse":
                    resolution = r
                break
    if not maps:
        raise FileNotFoundError("texture set %r: no files under textures/%s/ in %s (run fetch_assets.py)" % (
            role_or_id, asset_id, ", ".join(cache_roots())))
    return TextureSet(asset_id, maps, _tile_size(entry.get("tile_size_m")), resolution=resolution or "?", entry=entry,
                      **_displacement_calibration(entry))


def _tile_size(value):
    """Manifest ``tile_size_m`` (a ``[width, height]`` list, or one number) -> ``(width, height)`` in metres."""
    if isinstance(value, (int, float)) and value > 0:
        return (float(value), float(value))
    if isinstance(value, (list, tuple)) and len(value) >= 2 and value[0] > 0 and value[1] > 0:
        return (float(value[0]), float(value[1]))
    return DEFAULT_TILE_M


def _displacement_calibration(entry):
    """The manifest's measured height calibration of a texture entry, as :class:`TextureSet` arguments.

    ``displacement_scale_m`` and ``displacement.mean`` are written by ``verify_assets.py --write``. A
    missing, zero or negative scale (the fit failed) falls back to 1 cm about the map's mean and is
    reported as unreliable.
    """
    stats = entry.get("displacement") if isinstance(entry.get("displacement"), dict) else {}
    fit = entry.get("displacement_fit") if isinstance(entry.get("displacement_fit"), dict) else {}
    scale = entry.get("displacement_scale_m")
    measured = isinstance(scale, (int, float)) and scale > 0.0
    scale = float(scale) if measured else DEFAULT_DISPLACEMENT_SCALE_M
    mid = stats.get("mean")
    mid = float(mid) if isinstance(mid, (int, float)) and 0.0 <= mid <= 1.0 else DEFAULT_DISPLACEMENT_MID
    relief = None
    if isinstance(stats.get("p1"), (int, float)) and isinstance(stats.get("p99"), (int, float)):
        relief = (stats["p99"] - stats["p1"]) * scale
    return {"displacement_scale_m": scale, "displacement_mid": mid,
            "displacement_reliable": bool(measured and fit.get("reliable", True)), "relief_m": relief}


def hdri_file(role_or_id, res=None):
    """Absolute path of an HDRI (``hdris/<id>/<id>_<res>.exr|hdr``); ``res`` as in :func:`texture_set`.

    A path to an existing file is returned unchanged.
    """
    if os.path.isfile(str(role_or_id)):
        return os.path.abspath(str(role_or_id))
    _kind, _role, entry = find_asset(role_or_id, kind="hdris")
    asset_id = entry["id"]
    pat = re.compile(r"^%s_(\d+k)\.(exr|hdr)$" % re.escape(asset_id), re.IGNORECASE)
    by_res = {}
    for root in reversed(cache_roots()):
        directory = os.path.join(root, "hdris", asset_id)
        if os.path.isdir(directory):
            for fname in os.listdir(directory):
                m = pat.match(fname)
                if m:
                    by_res[m.group(1).lower()] = os.path.join(directory, fname)
    for r in _res_order(res):
        if r in by_res:
            return by_res[r]
    raise FileNotFoundError("HDRI %r: no file under hdris/%s/ in %s" % (role_or_id, asset_id, ", ".join(cache_roots())))


def model_file(role_or_id):
    """Absolute path of a model's pinned ``.gltf`` (``models/<id>/<id>_<res>.gltf``).

    :func:`import_model` may load a higher-resolution ``.gltf`` lying beside it (4k when it was fetched).
    """
    entry, root = model_entry(role_or_id)
    return os.path.join(root, entry["gltf"])


_MODEL_EXTRA_MAP = re.compile(r"^(?P<stem>.*?)_?(?P<kind>alpha|opacity)_(\d+k)\.(png|jpg)$", re.IGNORECASE)


def model_entry(role_or_id):
    """Resolve a model to ``(entry, cache_root)`` in the shape ``verify_assets.import_model`` wants.

    ``entry`` is the manifest entry when the model is listed in ``assets.json``. A model that only
    exists as a directory ``models/<id>/`` in a cache root gets an entry built from the directory
    listing: its ``.gltf`` and any ``textures/*_alpha_<res>.png`` / ``*_opacity_*`` cut-out maps (so leaf
    cards still work), but no texture variants. ``cache_root`` is the root that holds the ``.gltf``.
    """
    _kind, _role, entry = find_asset(role_or_id, kind="models")
    asset_id = entry["id"]
    for root in cache_roots():
        if "gltf" in entry:
            if os.path.isfile(os.path.join(root, entry["gltf"])):
                return entry, root
            continue
        directory = os.path.join(root, "models", asset_id)
        if not os.path.isdir(directory):
            continue
        gltfs = sorted(f for f in os.listdir(directory) if f.lower().endswith(".gltf"))
        if not gltfs:
            continue
        built = dict(entry)
        built["gltf"] = "models/%s/%s" % (asset_id, gltfs[0])
        extra = {}
        tex_dir = os.path.join(directory, "textures")
        for fname in sorted(os.listdir(tex_dir)) if os.path.isdir(tex_dir) else ():
            m = _MODEL_EXTRA_MAP.match(fname)
            if m:
                extra["%s_%s" % (m.group("stem"), m.group("kind").lower())] = "models/%s/textures/%s" % (asset_id, fname)
        if extra:
            built["extra_maps"] = extra
        return built, root
    raise FileNotFoundError("model %r: no .gltf under models/%s/ in %s (run fetch_assets.py)"
                            % (role_or_id, asset_id, ", ".join(cache_roots())))


def import_model(role_or_id, collection=None, name=None, variant=None, translucency=0.0):
    """Import a cached Poly Haven glTF model, repaired and ready to render. Returns the new objects.

    This goes through ``verify_assets.import_model`` (Blender's glTF importer followed by
    ``verify_assets.repair_imported_model``), never a bare import: the package's base-colour textures are
    jpg without an alpha channel, so a bare import renders every leaf, twig and grass card as an opaque
    rectangle. The repair wires the separately shipped alpha/opacity map into each cut-out material and
    applies texture variants. Nothing in the cache is executed; the file is parsed as data.

    Args:
        role_or_id: manifest role (``"ground_cover.grass_clumps_tall"``) or Poly Haven id.
        collection: a Collection, or a name to get/create; the new objects are moved into it.
        name: prefix for the new objects' names (``"<name>.<original>"``).
        variant: a key of the entry's ``"variants"`` (``"dry"`` for the grass sets, ``"oxide_grey"`` for
            Barrel_01 ...); ``None`` keeps the textures the .gltf references. ``KeyError`` if unknown.
        translucency: 0..1; above 0 the cut-out (leaf/grass) materials also let light through
            (see :func:`add_leaf_translucency`), which is what makes backlit foliage glow instead of
            going black. 0.3-0.5 suits grass and leaves.

    Poly Haven models are in metres, Z up, origin at the base. Sets that hold several pieces (the grass
    clumps, rock sets) lay them out in a row with every object's origin at its own base, so each can be
    scattered or placed on its own. The returned list holds meshes and any empties, deselected.
    """
    import sys

    if HERE not in sys.path:
        sys.path.insert(0, HERE)
    import verify_assets  # imports nothing but the standard library until it is used

    entry, root = model_entry(role_or_id)
    if variant is not None and variant not in entry.get("variants", {}):  # before anything is imported
        raise KeyError("%s has no variant %r (has: %s)" % (
            entry["id"], variant, ", ".join(entry.get("variants", {})) or "none"))
    with quiet_output(stderr=True):  # the importer logs every node at INFO and ignores its loglevel option
        new = verify_assets.import_model(entry, cache_root=root, variant=variant)
    if collection is not None:
        coll = get_collection(collection) if isinstance(collection, str) else collection
        for o in new:
            for c in list(o.users_collection):
                c.objects.unlink(o)
            coll.objects.link(o)
    if name:
        for o in new:
            o.name = "%s.%s" % (name, o.name)
    for o in new:
        o.select_set(False)
    if translucency > 0.0:
        add_leaf_translucency(new, translucency)
    return new


def cutout_materials(objects):
    """Materials on ``objects`` whose Principled BSDF has a linked Alpha input (leaf, grass, twig cards)."""
    found = []
    for o in objects:
        for slot in getattr(o, "material_slots", ()):
            mat = slot.material
            if mat is None or mat in found or mat.node_tree is None:
                continue
            bsdf = next((n for n in mat.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled"), None)
            if bsdf is not None and bsdf.inputs["Alpha"].is_linked:
                found.append(mat)
    return found


def add_leaf_translucency(objects, amount=0.4, tint=(1.0, 1.0, 0.85)):
    """Let light pass through the cut-out (leaf / grass card) materials of imported models.

    A leaf is a thin sheet: lit from behind it glows with its own colour. A plain Principled BSDF on a
    card is opaque, so backlit grass renders near black. This mixes ``amount`` of a Translucent BSDF
    (coloured by the base colour times ``tint``) into each material found by :func:`cutout_materials`,
    keeping the alpha cut-out. Materials already treated are skipped. Returns the materials changed.
    """
    changed = []
    for mat in cutout_materials(objects):
        tree = mat.node_tree
        if any(n.label == "hs leaf translucency" for n in tree.nodes):
            continue
        bsdf = next(n for n in tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")
        out = next((n for n in tree.nodes if n.bl_idname == "ShaderNodeOutputMaterial" and n.is_active_output), None)
        if out is None or not out.inputs["Surface"].is_linked:
            continue
        g = Graph(tree)
        base = bsdf.inputs["Base Color"]
        color = base.links[0].from_socket if base.is_linked else tuple(base.default_value)
        color = g.mix(1.0, color, tuple(tint)[:3] + (1.0,), "RGBA", blend="MULTIPLY")
        trans = g.node("ShaderNodeBsdfTranslucent")
        g.set(trans.inputs["Color"], color)
        if bsdf.inputs["Normal"].is_linked:
            g.link(bsdf.inputs["Normal"].links[0].from_socket, trans.inputs["Normal"])
        mix = g.node("ShaderNodeMixShader", label="hs leaf translucency")
        mix.inputs[0].default_value = float(amount)
        g.link(out.inputs["Surface"].links[0].from_socket, mix.inputs[1])
        g.link(trans.outputs["BSDF"], mix.inputs[2])
        # the cut-out must also hide the translucent lobe: holes stay holes
        alpha = bsdf.inputs["Alpha"].links[0].from_socket
        holes = g.node("ShaderNodeBsdfTransparent")
        cut = g.node("ShaderNodeMixShader", label="hs leaf cut-out")
        g.link(alpha, cut.inputs[0])
        g.link(holes.outputs["BSDF"], cut.inputs[1])
        g.link(mix.outputs["Shader"], cut.inputs[2])
        g.link(cut.outputs["Shader"], out.inputs["Surface"])
        changed.append(mat)
    return changed


# ------------------------------------------------------------------------------------------ scene + cycles


def reset_scene():
    """Start from an empty factory scene (no cube, camera or light). Returns the scene."""
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    scene.unit_settings.scale_length = 1.0
    return scene


def set_resolution(scene=None, width=1920, height=1080, percentage=100):
    """Set the render size in pixels."""
    scene = _scene(scene)
    scene.render.resolution_x = int(width)
    scene.render.resolution_y = int(height)
    scene.render.resolution_percentage = int(percentage)


def setup_cycles(scene=None, quality="preview", samples=None, resolution=None, threads=None, denoise=True,
                 guiding=False, persistent_data=False, clamp_indirect=10.0, caustics=False, seed=0,
                 dicing_rate=1.0, texture_limit=None):
    """Configure Cycles (CPU) for an exterior with dark interiors seen through openings.

    Args:
        quality: a key of :data:`QUALITY_PRESETS` (``"draft"``, ``"preview"``, ``"final"``, ``"hero"``) or
            a dict with the same keys.
        samples: override the preset's maximum sample count.
        resolution: ``(width, height)`` in pixels, or ``None`` to leave it.
        threads: CPU threads; ``None`` reads ``$HOMESTEAD_THREADS`` (default 2).
        denoise: OpenImageDenoise on the final image (albedo + normal guided). It is the only denoiser in
            this build.
        guiding: path guiding (Open PGL, CPU only). Helps interiors lit through windows; costs about
            10-20 % per sample, so it is off unless asked for.
        persistent_data: keep the BVH and images between renders in one process (faster multi-camera
            renders, more memory).
        clamp_indirect: firefly clamp for indirect light (0 = off). Direct light is never clamped.
        caustics: reflective/refractive caustics; off, they only add noise under a low sun on iron roofs.
        seed: sampling seed.
        dicing_rate: global multiplier on every adaptive-subdivision size (1 = as set per object,
            2 = half the micro-polygons per axis). Use > 1 for previews.
        texture_limit: ``None`` or a pixel size (``2048``; one of 128 ... 8192) to cap textures at render
            time (turns on Simplify, which is where Cycles keeps this setting).

    Returns the dict of settings applied (the preset merged with the overrides).
    """
    scene = _scene(scene)
    preset = dict(QUALITY_PRESETS[quality]) if isinstance(quality, str) else dict(quality)
    if samples is not None:
        preset["samples"] = int(samples)
    render, cyc = scene.render, None
    render.engine = "CYCLES"
    cyc = scene.cycles
    cyc.device = "CPU"
    render.threads_mode = "FIXED"
    render.threads = int(threads) if threads else thread_count()
    render.use_persistent_data = bool(persistent_data)
    if resolution is not None:
        set_resolution(scene, resolution[0], resolution[1])

    # Sampling: adaptive, so flat sunlit walls stop early and the dark interior / grass get the budget.
    cyc.samples = preset["samples"]
    cyc.use_adaptive_sampling = True
    cyc.adaptive_threshold = preset.get("threshold", 0.02)
    cyc.adaptive_min_samples = min(preset.get("min_samples", 0), preset["samples"])
    cyc.seed = int(seed)
    cyc.use_animated_seed = False
    cyc.time_limit = 0.0
    cyc.pixel_filter_type = "BLACKMAN_HARRIS"
    cyc.filter_width = 1.5

    # Denoising (OIDN). The enum is dynamic: in this build it only lists OPENIMAGEDENOISE.
    cyc.use_denoising = bool(denoise)
    if denoise:
        cyc.denoiser = "OPENIMAGEDENOISE"
        cyc.denoising_input_passes = "RGB_ALBEDO_NORMAL"
        cyc.denoising_prefilter = preset.get("prefilter", "ACCURATE")
        cyc.denoising_quality = preset.get("denoise_quality", "HIGH")
        cyc.denoising_use_gpu = False

    # Light paths. Diffuse bounces light the room behind a window; transparent bounces must be high
    # or stacked alpha-cut leaf/grass cards go black.
    cyc.max_bounces = preset.get("max_bounces", 8)
    cyc.diffuse_bounces = preset.get("diffuse", 4)
    cyc.glossy_bounces = preset.get("glossy", 4)
    cyc.transmission_bounces = preset.get("transmission", 6)
    cyc.transparent_max_bounces = preset.get("transparent", 16)
    cyc.volume_bounces = preset.get("volume", 0)
    cyc.min_light_bounces = 0
    cyc.min_transparent_bounces = 0
    cyc.sample_clamp_direct = 0.0
    cyc.sample_clamp_indirect = float(clamp_indirect)
    cyc.blur_glossy = 1.0
    cyc.caustics_reflective = bool(caustics)
    cyc.caustics_refractive = bool(caustics)
    cyc.use_light_tree = True
    cyc.light_sampling_threshold = 0.01
    cyc.use_fast_gi = False
    cyc.use_guiding = bool(guiding)
    if guiding:
        cyc.use_surface_guiding = True
        cyc.guiding_training_samples = min(128, preset["samples"])

    # Geometry / textures.
    cyc.dicing_rate = float(dicing_rate)
    cyc.offscreen_dicing_scale = 4.0
    cyc.max_subdivisions = 12
    cyc.debug_use_spatial_splits = False
    render.use_motion_blur = False
    render.film_transparent = False
    # The texture size cap is a "Simplify" setting and is ignored unless Simplify is on; the other
    # Simplify limits are left wide open so nothing else changes.
    render.use_simplify = bool(texture_limit)
    cyc.texture_limit_render = str(texture_limit) if texture_limit else "OFF"
    if texture_limit:
        render.simplify_subdivision_render = 6
        render.simplify_child_particles_render = 1.0
    render.compositor_device = "CPU"  # default is GPU, which a headless machine does not have
    render.compositor_precision = "FULL"
    preset["threads"] = render.threads
    return preset


def setup_color(scene=None, view="AgX", look="AgX - Medium High Contrast", exposure=0.0, gamma=1.0,
                white_balance_k=None):
    """Colour management for a photographic result.

    Args:
        view: ``"AgX"`` (default; filmic shoulder, desaturates highlights like film), ``"Filmic"``,
            ``"Khronos PBR Neutral"`` (keeps albedo colours, little highlight roll-off), ``"Standard"``
            (plain sRGB, clips), ``"ACES 2.0"``, ``"ACES 1.3"``, ``"Raw"``.
        look: a look of that view or ``"None"``. AgX looks are prefixed (``"AgX - Punchy"``,
            ``"AgX - Medium High Contrast"`` ...); Filmic / Standard / Khronos looks are not
            (``"Medium High Contrast"``). A look that does not exist for the view is replaced by ``"None"``.
        exposure: stops, applied before the view transform.
        gamma: extra display gamma (leave at 1).
        white_balance_k: scene white point in kelvin to adapt from (e.g. 5200 cools a warm sunset),
            or ``None`` for no white balance.

    Returns ``(view, look)`` as actually set.
    """
    scene = _scene(scene)
    scene.display_settings.display_device = "sRGB"
    vs = scene.view_settings
    vs.view_transform = view
    try:
        vs.look = look
    except TypeError:
        prefixed = "%s - %s" % (view, look)
        try:
            vs.look = prefixed
        except TypeError:
            vs.look = "None"
    vs.exposure = float(exposure)
    vs.gamma = float(gamma)
    vs.use_white_balance = white_balance_k is not None
    if white_balance_k is not None:
        vs.white_balance_temperature = float(white_balance_k)
    return vs.view_transform, vs.look


# --------------------------------------------------------------------------------------- node-graph helper


def socket(sockets, key):
    """Find a node socket by *identifier* first, then by name.

    ``node.inputs["..."]`` looks up by display name only, and several Blender 5.x nodes have sockets
    whose names repeat ("A"/"B"/"Result" on Mix, two "Kernel" on Glare) or differ from the identifier
    ("Factor" is ``Fac`` on older nodes, Glare "Threshold" is ``Highlights Threshold``).
    """
    for s in sockets:
        if s.identifier == key:
            return s
    return sockets[key]


class Graph:
    """Terse builder around a node tree (shader, world, compositor or geometry).

    Inputs may be given as a constant or as an output socket of another node; ``set`` picks
    ``default_value`` or a link accordingly. New nodes are laid out left to right in rows so a saved
    .blend is readable. All methods that create a node return its (first useful) output socket unless
    they are called ``node``, which returns the node.
    """

    COLUMN_W = 220.0
    ROW_H = 170.0
    ROW_LEN = 10

    def __init__(self, tree, clear=False):
        self.tree = tree
        if clear:
            tree.nodes.clear()
        self._count = len(tree.nodes)

    def node(self, type_name, label=None, **props):
        """Create a node of ``bl_idname`` ``type_name`` and set attributes from ``props``."""
        n = self.tree.nodes.new(type_name)
        n.location = ((self._count % self.ROW_LEN) * self.COLUMN_W, -(self._count // self.ROW_LEN) * self.ROW_H)
        self._count += 1
        if label:
            n.label = label
        for key, value in props.items():
            setattr(n, key, value)
        return n

    def link(self, output, input_):
        """Link an output socket to an input socket."""
        return self.tree.links.new(output, input_)

    def set(self, input_, value):
        """Feed ``value`` into an input socket: a socket is linked, anything else becomes the default."""
        if value is None:
            return
        if isinstance(value, bpy.types.NodeSocket):
            self.link(value, input_)
            return
        current = input_.default_value
        if hasattr(current, "__len__") and not isinstance(current, str):
            value = tuple(value) if hasattr(value, "__len__") else (value,) * len(current)
            if len(value) < len(current):  # rgb -> rgba, xy -> xyz
                value = value + tuple(current)[len(value):]
            input_.default_value = value[:len(current)]
        else:
            input_.default_value = value

    def group(self, group_tree, label=None, **inputs):
        """Instance a node group; ``inputs`` maps input names to constants or sockets. Returns the node."""
        kind = {"ShaderNodeTree": "ShaderNodeGroup", "GeometryNodeTree": "GeometryNodeGroup",
                "CompositorNodeTree": "CompositorNodeGroup"}[self.tree.bl_idname]
        n = self.node(kind, label=label or group_tree.name)
        n.node_tree = group_tree
        for key, value in inputs.items():
            self.set(n.inputs[key], value)
        return n

    def value(self, v, label=None):
        """Value node holding the constant ``v``; returns its output socket (one knob feeding many inputs)."""
        n = self.node("ShaderNodeValue", label=label)
        n.outputs[0].default_value = float(v)
        return n.outputs[0]

    def math(self, op, a, b=None, c=None, clamp=False):
        """Scalar Math node (``op`` like ``"MULTIPLY"``, ``"MAXIMUM"``, ``"SMOOTH_MIN"`` ...)."""
        n = self.node("ShaderNodeMath", operation=op, use_clamp=clamp)
        for socket, v in zip(n.inputs, (a, b, c)):
            self.set(socket, v)
        return n.outputs[0]

    def vmath(self, op, a, b=None, scale=None, c=None):
        """Vector Math node; returns the vector output, or the float for ``DOT_PRODUCT``/``LENGTH``/``DISTANCE``."""
        n = self.node("ShaderNodeVectorMath", operation=op)
        vectors = [s for s in n.inputs if s.type == "VECTOR"]  # 5.x: sockets exist only if the operation uses them
        for socket, v in zip(vectors, (a, b, c)):
            self.set(socket, v)
        if scale is not None:
            self.set(n.inputs["Scale"], scale)
        return n.outputs["Value"] if op in ("DOT_PRODUCT", "LENGTH", "DISTANCE") else n.outputs["Vector"]

    def separate_xyz(self, v):
        """Split the vector ``v``; returns the three float output sockets ``(x, y, z)``."""
        n = self.node("ShaderNodeSeparateXYZ")
        self.set(n.inputs[0], v)
        return n.outputs[0], n.outputs[1], n.outputs[2]

    def combine_xyz(self, x=0.0, y=0.0, z=0.0):
        """Build a vector from three floats or float sockets; returns the vector output socket."""
        n = self.node("ShaderNodeCombineXYZ")
        for socket, v in zip(n.inputs, (x, y, z)):
            self.set(socket, v)
        return n.outputs[0]

    def mix(self, factor, a, b, data_type="RGBA", blend="MIX", clamp_result=False):
        """Mix node. ``data_type`` is ``"RGBA"``, ``"FLOAT"`` or ``"VECTOR"``; ``blend`` applies to colours."""
        n = self.node("ShaderNodeMix", data_type=data_type, blend_type=blend if data_type == "RGBA" else "MIX",
                      clamp_factor=True, clamp_result=clamp_result)
        suffix = {"RGBA": "Color", "FLOAT": "Float", "VECTOR": "Vector"}[data_type]
        self.set(socket(n.inputs, "Factor_Float"), factor)
        self.set(socket(n.inputs, "A_" + suffix), a)
        self.set(socket(n.inputs, "B_" + suffix), b)
        return socket(n.outputs, "Result_" + suffix)

    def map_range(self, v, from_min=0.0, from_max=1.0, to_min=0.0, to_max=1.0, clamp=True,
                  interpolation="LINEAR"):
        """Map Range node (float); ``interpolation`` is ``LINEAR``, ``SMOOTHSTEP``, ``SMOOTHERSTEP`` or
        ``STEPPED``. Every argument may be a number or a socket. Returns the result socket."""
        n = self.node("ShaderNodeMapRange", clamp=clamp, interpolation_type=interpolation)
        for name, val in (("Value", v), ("From Min", from_min), ("From Max", from_max), ("To Min", to_min),
                          ("To Max", to_max)):
            self.set(n.inputs[name], val)
        return n.outputs["Result"]


def new_group(name, tree_type, inputs=(), outputs=()):
    """Create a node group with an interface.

    ``inputs`` / ``outputs`` are ``(name, socket_type[, default])`` tuples, ``socket_type`` being
    ``"NodeSocketFloat"``, ``"NodeSocketVector"``, ``"NodeSocketColor"``, ``"NodeSocketShader"``,
    ``"NodeSocketGeometry"``, ``"NodeSocketInt"``, ``"NodeSocketBool"``, ``"NodeSocketString"``,
    ``"NodeSocketCollection"``, ``"NodeSocketObject"`` ... Returns ``(tree, graph, input_node, output_node)``.
    Blender 5.x: sockets are made with ``tree.interface.new_socket`` (``tree.inputs`` is gone).
    """
    tree = bpy.data.node_groups.new(name, tree_type)
    for spec, in_out in [(s, "INPUT") for s in inputs] + [(s, "OUTPUT") for s in outputs]:
        socket = tree.interface.new_socket(spec[0], in_out=in_out, socket_type=spec[1])
        if len(spec) > 2 and spec[2] is not None and hasattr(socket, "default_value"):
            socket.default_value = spec[2]
    g = Graph(tree)
    return tree, g, g.node("NodeGroupInput"), g.node("NodeGroupOutput")


# --------------------------------------------------------------------------------------------------- world

HDRI_SUN_CLAMP = 50.0  # radiance above which HDRI pixels count as "the sun" (sky is < ~15 in Poly Haven HDRIs)
HDRI_SUN_CONE_DEG = 10.0  # energy above the clamp within this angle of the peak goes into the sun lamp
SKY_STRENGTH_MATCHING_HDRI = 0.1  # physical sky -> about the exposure of a Poly Haven HDRI at strength 1
_LUMA = (0.2126, 0.7152, 0.0722)
_hdri_analysis_cache = {}


def analyse_hdri(path, clamp=HDRI_SUN_CLAMP):
    """Measure the sun in an equirectangular HDRI (numpy; about a second for a 4k image).

    Returns a dict:
        ``u``, ``v``: sun position as a fraction of the image (u from the left, v from the top);
        ``azimuth_deg``: world azimuth ``atan2(y, x)`` of the sun with an unrotated Environment Texture
        (image centre faces +X, u = 0.75 faces -Y);
        ``elevation_deg``; ``direction``: unit vector towards the sun, unrotated;
        ``sun_irradiance_rgb``: W/m2 on a surface facing the sun carried by the pixels brighter than
        ``clamp`` near the sun: exactly the strength a sun lamp needs to replace them;
        ``sun_color``: that, normalised to max 1; ``peak_radiance``; ``clamp``;
        ``horizontal_irradiance``: luminance W/m2 falling on level ground (sun + sky);
        ``exposure_ev``: the exposure (stops) at which a level 18 % grey card renders as 18 %, a
        neutral starting point for :func:`setup_color` (sun-facing walls under a low sun are brighter
        than level ground, so expose 0.5-1 stop lower still to hold them).
    """
    import numpy as np

    key = (os.path.abspath(path), float(clamp))
    if key in _hdri_analysis_cache:
        return _hdri_analysis_cache[key]
    existing = {i.name for i in bpy.data.images}
    img = bpy.data.images.load(path, check_existing=False)
    try:
        w, h = img.size
        px = np.empty(w * h * 4, dtype=np.float32)
        img.pixels.foreach_get(px)
    finally:
        if img.name not in existing:
            bpy.data.images.remove(img)
    px = px.reshape(h, w, 4)[..., :3]  # row 0 is the bottom of the image
    lum = px @ np.array(_LUMA, dtype=np.float32)
    row, col = np.unravel_index(int(np.argmax(lum)), lum.shape)
    elev = ((np.arange(h) + 0.5) / h - 0.5) * math.pi  # per row
    # light arriving on a horizontal surface from the whole upper hemisphere (sun included)
    row_weight = (2.0 * math.pi / w) * (math.pi / h) * np.cos(elev) * np.clip(np.sin(elev), 0.0, None)
    horizontal = float((lum.sum(axis=1, dtype=np.float64) * row_weight).sum())
    azim = (0.5 - (np.arange(w) + 0.5) / w) * 2.0 * math.pi  # per column, unrotated world azimuth
    peak_dir = np.array([math.cos(azim[col]) * math.cos(elev[row]), math.sin(azim[col]) * math.cos(elev[row]),
                         math.sin(elev[row])])
    # Work in a window around the peak (the sun's glow never spans more than a few degrees).
    half_rows = int(math.ceil(HDRI_SUN_CONE_DEG / 180.0 * h)) + 1
    r0, r1 = max(0, row - half_rows), min(h, row + half_rows + 1)
    half_cols = min(w // 2, int(math.ceil(HDRI_SUN_CONE_DEG / 360.0 * w / max(0.05, math.cos(elev[row])))) + 1)
    cols = np.arange(col - half_cols, col + half_cols + 1) % w
    win = px[r0:r1][:, cols]
    el = elev[r0:r1][:, None]
    az = azim[cols][None, :]
    dirs = np.stack([np.cos(az) * np.cos(el), np.sin(az) * np.cos(el), np.sin(el) * np.ones_like(az)], axis=-1)
    in_cone = (dirs @ peak_dir) >= math.cos(math.radians(HDRI_SUN_CONE_DEG))
    solid_angle = (2.0 * math.pi / w) * (math.pi / h) * np.cos(el)
    mx = win.max(axis=2)
    excess = win * np.clip(1.0 - clamp / np.maximum(mx, 1e-9), 0.0, None)[..., None] * in_cone[..., None]
    irradiance = (excess * solid_angle[..., None]).sum(axis=(0, 1))
    weight = (excess @ np.array(_LUMA, dtype=np.float32)) * solid_angle
    if weight.sum() > 0.0:
        d = (dirs * weight[..., None]).sum(axis=(0, 1))
        d = d / np.linalg.norm(d)
    else:  # overcast: no sun above the clamp, report the brightest spot
        d = peak_dir
    azimuth = math.degrees(math.atan2(d[1], d[0]))
    elevation = math.degrees(math.asin(max(-1.0, min(1.0, float(d[2])))))
    e = [float(x) for x in irradiance]
    result = {
        "u": (0.5 - azimuth / 360.0) % 1.0, "v": 0.5 - elevation / 180.0,
        "azimuth_deg": azimuth, "elevation_deg": elevation, "direction": [float(x) for x in d],
        "sun_irradiance_rgb": e, "sun_color": [x / max(max(e), 1e-9) for x in e] if max(e) > 0 else [1.0, 1.0, 1.0],
        "peak_radiance": float(lum[row, col]), "clamp": float(clamp),
        "horizontal_irradiance": horizontal,
        "exposure_ev": math.log2(math.pi / horizontal) if horizontal > 0.0 else 0.0,
    }
    _hdri_analysis_cache[key] = result
    return result


def hdri_rotation_for_azimuth(sun_azimuth_unrotated_deg, wanted_azimuth_deg):
    """Mapping-node Z rotation (degrees) that moves the HDRI sun to ``wanted_azimuth_deg``.

    A Mapping node (type Point) rotated about Z by +r between Texture Coordinate > Generated and the
    Environment Texture turns the sky by -r (measured with a pole-shadow render).
    """
    return ((sun_azimuth_unrotated_deg - wanted_azimuth_deg + 180.0) % 360.0) - 180.0


def add_sun(scene=None, azimuth_deg=SUN_AZIMUTH_DEG, elevation_deg=SUN_ELEVATION_DEG, strength=10.0, color=(1.0, 0.95, 0.88),
            angle_deg=SUN_ANGULAR_DIAMETER_DEG, name="Sun", collection=None):
    """Add a sun lamp shining from the given direction.

    Args:
        azimuth_deg, elevation_deg: where the sun is in the sky (azimuth ``atan2(y, x)``); the defaults
            are the project sun of ART_DIRECTION.md 5.1.
        strength: irradiance in W/m2 on a surface facing the sun (Blender's sun "Strength").
            A white diffuse card facing a sun of strength S has radiance S/pi.
        color: light colour (linear RGB).
        angle_deg: angular diameter; 0.53 is the real sun, larger softens the shadow edges.

    Returns the lamp object.
    """
    scene = _scene(scene)
    data = bpy.data.lights.new(name, "SUN")
    data.energy = float(strength)
    data.color = tuple(color)[:3]
    data.angle = math.radians(angle_deg)
    obj = bpy.data.objects.new(name, data)
    (collection or scene.collection).objects.link(obj)
    aim_sun(obj, azimuth_deg, elevation_deg)
    return obj


def aim_sun(sun_obj, azimuth_deg, elevation_deg):
    """Rotate a sun lamp so its light arrives from the given azimuth/elevation."""
    towards_sun = direction_from_angles(azimuth_deg, elevation_deg)
    sun_obj.rotation_euler = towards_sun.to_track_quat("Z", "Y").to_euler()  # a lamp shines along its -Z
    sun_obj.location = towards_sun * 30.0 + Vector((0.0, 0.0, 5.0))  # position is irrelevant; keep it tidy


def setup_world_hdri(scene=None, hdri="late_afternoon_clear", rotation_deg=0.0, strength=1.0,
                     sun_azimuth_deg=None, sun_lamp=False, sun_strength=1.0, sun_angle_deg=SUN_ANGULAR_DIAMETER_DEG,
                     sun_clamp=HDRI_SUN_CLAMP, background_strength=None, res=None, sun_elevation_deg=None):
    """Light the scene with an HDRI environment, optionally moving its sun into a separate sun lamp.

    Args:
        hdri: asset role/id (``"late_afternoon_clear"``) or a path to an .exr/.hdr.
        rotation_deg: Z rotation of the mapping (turns the sky by ``-rotation_deg``); ignored when
            ``sun_azimuth_deg`` is given.
        sun_azimuth_deg: put the HDRI's sun at this world azimuth (``atan2(y, x)``; -90 = light square
            onto the house front, 180 = from -X, -60 = the project sun :data:`SUN_AZIMUTH_DEG`). The
            rotation is derived from the measured sun.
        strength: multiplier on the whole environment (and on the extracted sun).
        sun_lamp: if True, the pixels brighter than ``sun_clamp`` are clamped out of the environment and
            a sun lamp carrying exactly that energy is added in the same direction. The lighting is the
            same as the HDRI alone, but shadows are crisp, the noise is lower and the sun/sky ratio can
            be graded with ``sun_strength``. If False the HDRI lights the scene unmodified.
        sun_strength: multiplier on the extracted sun lamp only (1 = as photographed).
        sun_angle_deg: angular diameter of the lamp (0.53 = real sun; 1-3 softens shadows a little).
        background_strength: what the camera sees of the sky, as a multiplier; ``None`` = same as lighting.
        res: HDRI resolution on disk to use (``"2k"`` for previews), default best available.
        sun_elevation_deg: only with ``sun_lamp``: stand the lamp at this elevation instead of where the
            HDRI's sun was photographed (the primary HDRI's sun is at 18 degrees, the art bible wants 28).
            The sky keeps its own, now sunless, bright patch at the photographed height; with a
            difference of 10 degrees that is not noticeable in the lighting, only in a mirror.

    Returns a dict: ``world``, ``sun`` (lamp object or None), ``rotation_deg``, ``sun_azimuth_deg``,
    ``sun_elevation_deg``, ``sun_direction`` (Vector towards the sun), ``hdri_path``, ``exposure_ev``
    (exposure in stops that renders level 18 % grey as 18 % under this light, lamp included; pass it
    to :func:`setup_color`), ``analysis`` (:func:`analyse_hdri`).
    """
    scene = _scene(scene)
    path = hdri_file(hdri, res=res)
    info = analyse_hdri(path, clamp=sun_clamp)
    if sun_azimuth_deg is not None:
        rotation_deg = hdri_rotation_for_azimuth(info["azimuth_deg"], sun_azimuth_deg)
    azimuth = ((info["azimuth_deg"] - rotation_deg + 180.0) % 360.0) - 180.0

    world = bpy.data.worlds.new("hs_world_hdri")
    scene.world = world
    g = Graph(world.node_tree, clear=True)
    coord = g.node("ShaderNodeTexCoord")
    mapping = g.node("ShaderNodeMapping", vector_type="POINT")
    mapping.inputs["Rotation"].default_value = (0.0, 0.0, math.radians(rotation_deg))
    g.link(coord.outputs["Generated"], mapping.inputs["Vector"])
    env = g.node("ShaderNodeTexEnvironment", label="HDRI", projection="EQUIRECTANGULAR", interpolation="Linear")
    env.image = bpy.data.images.load(path, check_existing=True)
    g.link(mapping.outputs["Vector"], env.inputs["Vector"])
    color = env.outputs["Color"]
    if sun_lamp:  # scale each pixel so that its largest channel is at most sun_clamp (keeps the hue)
        sep = g.node("ShaderNodeSeparateColor", mode="RGB")
        g.link(color, sep.inputs["Color"])
        largest = g.math("MAXIMUM", g.math("MAXIMUM", sep.outputs[0], sep.outputs[1]), sep.outputs[2])
        factor = g.math("MINIMUM", g.math("DIVIDE", float(sun_clamp), g.math("MAXIMUM", largest, 1e-6)), 1.0)
        color = g.vmath("SCALE", color, scale=factor)
    background = g.node("ShaderNodeBackground", label="Lighting")
    g.set(background.inputs["Color"], color)
    background.inputs["Strength"].default_value = float(strength)
    shader = background.outputs["Background"]
    if background_strength is not None and background_strength != strength:
        seen = g.node("ShaderNodeBackground", label="Camera")
        g.set(seen.inputs["Color"], color)
        seen.inputs["Strength"].default_value = float(background_strength)
        path_info = g.node("ShaderNodeLightPath")
        mix = g.node("ShaderNodeMixShader")
        g.link(path_info.outputs["Is Camera Ray"], mix.inputs[0])
        g.link(shader, mix.inputs[1])
        g.link(seen.outputs["Background"], mix.inputs[2])
        shader = mix.outputs[0]
    out = g.node("ShaderNodeOutputWorld")
    g.link(shader, out.inputs["Surface"])
    world.cycles.sampling_method = "AUTOMATIC"  # importance-sample the map (essential for an HDRI sun)
    world.cycles_visibility.camera = True

    sun = None
    elevation = info["elevation_deg"]
    horizontal = info["horizontal_irradiance"]  # luminance W/m2 on level ground, HDRI as photographed
    if sun_lamp and max(info["sun_irradiance_rgb"]) > 0.0:
        if sun_elevation_deg is not None:
            elevation = float(sun_elevation_deg)
        energy = max(info["sun_irradiance_rgb"]) * strength * sun_strength
        sun = add_sun(scene, azimuth, elevation, strength=energy, color=info["sun_color"],
                      angle_deg=sun_angle_deg, name="hs_sun")
        # the lamp replaces the HDRI's sun: account for its strength and height in the neutral exposure
        sun_luminance = sum(c * w for c, w in zip(info["sun_irradiance_rgb"], _LUMA))
        horizontal += sun_luminance * (sun_strength * max(0.0, math.sin(math.radians(elevation)))
                                       - max(0.0, math.sin(math.radians(info["elevation_deg"]))))
    exposure_ev = math.log2(math.pi / (horizontal * strength)) if horizontal * strength > 0.0 else 0.0
    return {"world": world, "sun": sun, "rotation_deg": rotation_deg, "sun_azimuth_deg": azimuth,
            "sun_elevation_deg": elevation, "sun_direction": direction_from_angles(azimuth, elevation),
            "hdri_path": path, "exposure_ev": exposure_ev, "analysis": info}


def setup_world_sky(scene=None, sun_azimuth_deg=SUN_AZIMUTH_DEG, sun_elevation_deg=SUN_ELEVATION_DEG,
                    strength=SKY_STRENGTH_MATCHING_HDRI,
                    sky_type="MULTIPLE_SCATTERING", sun_disc=True, sun_size_deg=SUN_ANGULAR_DIAMETER_DEG,
                    sun_intensity=1.0, altitude_m=1200.0, air=1.0, aerosol=1.0, ozone=1.0):
    """Physical-sky world (no HDRI needed): the fallback when no HDRI fits or for sun studies.

    Blender 5.3 sky models: ``"MULTIPLE_SCATTERING"`` (new default, most accurate at low sun),
    ``"SINGLE_SCATTERING"`` (what 4.x called Nishita), and the legacy ``"HOSEK_WILKIE"`` / ``"PREETHAM"``
    (no sun disc, no shadows: do not use). The sun is part of the sky texture (``sun_disc``), so no lamp
    is needed; its radiance is physical, hence the small default ``strength`` which brings exposure in
    line with a Poly Haven HDRI at strength 1.

    Args:
        sun_azimuth_deg, sun_elevation_deg: sun position (azimuth ``atan2(y, x)``); the defaults are the
            project sun of ART_DIRECTION.md 5.1.
        aerosol: haze/dust (1 = clear rural air; 2-4 gives the warm hazy horizon of a dry afternoon).
        altitude_m: height above sea level (the highveld is 1200-1700 m).

    Returns a dict: ``world``, ``sun`` (None), ``sun_direction``, ``sun_azimuth_deg``, ``sun_elevation_deg``,
    ``exposure_ev`` (a rough neutral exposure for a low sun at the default strength).
    """
    scene = _scene(scene)
    world = bpy.data.worlds.new("hs_world_sky")
    scene.world = world
    g = Graph(world.node_tree, clear=True)
    sky = g.node("ShaderNodeTexSky", sky_type=sky_type)
    if sky_type in ("MULTIPLE_SCATTERING", "SINGLE_SCATTERING"):
        sky.sun_disc = bool(sun_disc)
        sky.sun_size = math.radians(sun_size_deg)
        sky.sun_intensity = float(sun_intensity)
        sky.sun_elevation = math.radians(sun_elevation_deg)
        sky.sun_rotation = math.radians(90.0 - sun_azimuth_deg)  # rotation 0 puts the sun at +Y, clockwise
        sky.altitude = float(altitude_m)
        sky.air_density = float(air)
        sky.aerosol_density = float(aerosol)  # 4.x name: dust_density
        sky.ozone_density = float(ozone)
    else:
        sky.sun_direction = direction_from_angles(sun_azimuth_deg, sun_elevation_deg)
    background = g.node("ShaderNodeBackground")
    g.link(sky.outputs["Color"], background.inputs["Color"])
    background.inputs["Strength"].default_value = float(strength)
    out = g.node("ShaderNodeOutputWorld")
    g.link(background.outputs["Background"], out.inputs["Surface"])
    world.cycles.sampling_method = "AUTOMATIC"
    return {"world": world, "sun": None, "sun_azimuth_deg": sun_azimuth_deg, "sun_elevation_deg": sun_elevation_deg,
            "sun_direction": direction_from_angles(sun_azimuth_deg, sun_elevation_deg),
            "exposure_ev": -0.8 - math.log2(max(strength / SKY_STRENGTH_MATCHING_HDRI, 1e-6))}


# ----------------------------------------------------------------------------------------------- materials
#
# A material is assembled from *layers*. A Layer is just the set of sockets (colour, roughness, metallic,
# normal, height, AO) that one PBR set contributes to a node tree; layers are blended channel by channel
# with a mask (mix_layers) and the result is wired into one Principled BSDF (finish_material). Blending
# channels instead of two BSDFs keeps the shader cheap and lets true displacement follow the blend.
#
# Projection modes (how a set is mapped without hand-made UVs):
#   "box"   three planar projections along the axes of ``space``, blended by the normal (triplanar).
#           blend = 0 picks the dominant axis only: one texture lookup per map instead of three, with a
#           hard switch at 45 degrees that hides inside a bevel; right for boxy pieces. blend > 0 costs
#           three lookups per map and is for rounded things (stones, posts, daub).
#   "uv"    the mesh's UV map, which is expected to be in METRES (make_box / box_unwrap write such UVs,
#           with U along the piece's local X). Cheapest, and the only mode that follows each board of a
#           joined mesh.
# Space of a box projection:
#   "world"   coordinates and normal are world space: texture continues across every piece that is
#             coplanar, however the pieces are split, rotated or instanced. Walls, ground, roofs.
#   "object"  coordinates are the object's own (times its scale, so metres stay metres): the texture is
#             glued to the piece and turns with it. Boards, posts, props. Model every long piece ALONG
#             LOCAL X (make_board does) and rotate the object into place: texture U then runs along the
#             piece on all four long faces, and a scan whose grain runs along V (all the wood sets except
#             brown_planks_09) needs rotation_deg=90. A piece built along local Z has V along its length
#             instead (rotation_deg=0 for the same scan), so it cannot share that material.
# Projection frames (u, v) seen from outside, Z up: +X face (y, z), -X (-y, z), +Y (-x, z), -Y (x, z),
# +Z (x, y), -Z (-x, y). Nothing is mirrored, so text and normal maps read correctly on every face.

BOX_BLEND_DEFAULT = 0.0  # 0 = dominant axis only (1 lookup per map)
NONCOLOR = "Non-Color"


def load_image(path, colorspace="sRGB"):
    """Load (or reuse) an image datablock and set its colour space (``"sRGB"`` or ``"Non-Color"``)."""
    img = bpy.data.images.load(path, check_existing=True)
    if img.colorspace_settings.name != colorspace:
        img.colorspace_settings.name = colorspace
    return img


def new_material(name):
    """Create an empty node material. Returns ``(material, Graph)``.

    Blender 5.x: materials always have a node tree (``use_nodes`` is deprecated and need not be set).
    """
    mat = bpy.data.materials.new(name)
    return mat, Graph(mat.node_tree, clear=True)


class Layer:
    """Channels of one surface inside a node tree. Each is an output socket, a constant, or ``None``.

    ``color`` (RGB), ``roughness``, ``metallic``, ``ao`` (1 = unoccluded), ``height`` (METRES relative to
    the set's mid level, positive outwards), ``normal`` (world-space vector) and ``normal_original``
    (True when ``normal`` is valid on top of true displacement, see :func:`finish_material`).
    """

    __slots__ = ("color", "roughness", "metallic", "ao", "height", "normal", "normal_original", "name")

    def __init__(self, color=(0.8, 0.8, 0.8, 1.0), roughness=0.5, metallic=0.0, ao=None, height=None,
                 normal=None, normal_original=False, name=""):
        self.color = color
        self.roughness = roughness
        self.metallic = metallic
        self.ao = ao
        self.height = height
        self.normal = normal
        self.normal_original = normal_original
        self.name = name


def _space_inputs(g, space):
    """Position (metres) and unit normal in ``space`` (``"world"`` or ``"object"``) as sockets."""
    geo = g.node("ShaderNodeNewGeometry")
    if space == "world":
        return geo.outputs["Position"], geo.outputs["Normal"]
    coord = g.node("ShaderNodeTexCoord")
    scale = []
    for axis in ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0)):  # object scale = length of each basis vector
        vt = g.node("ShaderNodeVectorTransform", vector_type="VECTOR", convert_from="OBJECT", convert_to="WORLD")
        vt.inputs["Vector"].default_value = axis
        scale.append(g.vmath("LENGTH", vt.outputs["Vector"]))
    position = g.vmath("MULTIPLY", coord.outputs["Object"], g.combine_xyz(*scale))
    nt = g.node("ShaderNodeVectorTransform", vector_type="NORMAL", convert_from="WORLD", convert_to="OBJECT")
    g.link(geo.outputs["Normal"], nt.inputs["Vector"])
    return position, g.vmath("NORMALIZE", nt.outputs["Vector"])


_COORD_INPUTS = (
    ("Tile", "NodeSocketVector", (2.0, 2.0, 1.0)),  # metres per repeat (u, v)
    ("Rotation", "NodeSocketFloat", 0.0),  # radians, turns the texture counter-clockwise on the surface
    ("Random Offset", "NodeSocketFloat", 0.0),  # 0..1 of a tile, per object
    ("Random Rotation", "NodeSocketFloat", 0.0),  # +/- radians, per object
    ("Random Flip", "NodeSocketFloat", 0.0),  # 1 = turn half of the objects by 180 degrees
    ("Island Random", "NodeSocketFloat", 0.0),  # 1 = randomise per mesh island too (joined boards)
    ("Seed", "NodeSocketFloat", 0.0),
    ("Blend", "NodeSocketFloat", 0.2),  # box blend width (soft variant only)
)


def _random_and_angle(g, gin):
    """Per-object random colours and the final texture angle; shared by the coordinate groups."""
    info = g.node("ShaderNodeObjectInfo")
    geo = g.node("ShaderNodeNewGeometry")
    island = g.math("MULTIPLY", geo.outputs["Random Per Island"], gin.outputs["Island Random"])
    seed_vec = g.combine_xyz(info.outputs["Random"], island, gin.outputs["Seed"])
    noise_a = g.node("ShaderNodeTexWhiteNoise", noise_dimensions="4D")
    g.link(seed_vec, noise_a.inputs["Vector"])
    noise_a.inputs["W"].default_value = 0.37
    noise_b = g.node("ShaderNodeTexWhiteNoise", noise_dimensions="4D")
    g.link(seed_vec, noise_b.inputs["Vector"])
    noise_b.inputs["W"].default_value = 7.91
    ra, rb, rc = g.separate_xyz(noise_a.outputs["Color"])
    swing = g.math("MULTIPLY", g.math("MULTIPLY_ADD", rc, 2.0, -1.0), gin.outputs["Random Rotation"])
    flip = g.math("MULTIPLY", g.math("GREATER_THAN", g.math("FRACT", g.math("MULTIPLY", rc, 17.0)), 0.5),
                  g.math("MULTIPLY", gin.outputs["Random Flip"], math.pi))
    angle = g.math("ADD", g.math("ADD", gin.outputs["Rotation"], swing), flip)
    offset = g.vmath("SCALE", g.combine_xyz(ra, rb, 0.0), scale=gin.outputs["Random Offset"])
    return angle, offset, noise_b.outputs["Color"]


def _finish_uv(g, gin, uv0, angle, offset):
    """Rotate a metre-scaled (u, v, 0) by ``angle``, divide by the tile size and add the random offset."""
    rot = g.node("ShaderNodeVectorRotate", rotation_type="Z_AXIS")
    g.link(uv0, rot.inputs["Vector"])
    g.link(g.math("MULTIPLY", angle, -1.0), rot.inputs["Angle"])
    return g.vmath("ADD", g.vmath("DIVIDE", rot.outputs["Vector"], gin.outputs["Tile"]), offset)


def _signs(g, normal):
    """(sx, sy, sz) = +1 or -1 per component of ``normal`` (zero counts as +1), and (|nx|, |ny|, |nz|)."""
    nx, ny, nz = g.separate_xyz(normal)
    signs = [g.math("MULTIPLY_ADD", g.math("LESS_THAN", c, 0.0), -2.0, 1.0) for c in (nx, ny, nz)]
    return signs, [g.math("ABSOLUTE", c) for c in (nx, ny, nz)]


def _coords_group(space, soft):
    """Node group computing box-projection UVs and tangent frames in ``space`` (built once, reused)."""
    name = "HS Box Coords %s %s" % (space.title(), "Soft" if soft else "Hard")
    if name in bpy.data.node_groups:
        return bpy.data.node_groups[name]
    vec = "NodeSocketVector"
    if soft:
        outs = [(n, vec) for axis in "XYZ" for n in ("UV " + axis, "T " + axis, "B " + axis, "N " + axis)]
        outs.append(("Weights", vec))
    else:
        outs = [("UV", vec), ("T", vec), ("B", vec), ("N", vec)]
    outs += [("Normal", vec), ("Angle", "NodeSocketFloat"), ("Random", "NodeSocketColor")]
    tree, g, gin, gout = new_group(name, "ShaderNodeTree", _COORD_INPUTS, outs)
    position, normal = _space_inputs(g, space)
    angle, offset, random_color = _random_and_angle(g, gin)
    (sx, sy, sz), (ax, ay, az) = _signs(g, normal)
    px, py, pz = g.separate_xyz(position)
    if soft:
        frames = {
            "X": (g.combine_xyz(g.math("MULTIPLY", sx, py), pz, 0.0), g.combine_xyz(0.0, sx, 0.0), (0.0, 0.0, 1.0),
                  g.combine_xyz(sx, 0.0, 0.0)),
            "Y": (g.combine_xyz(g.math("MULTIPLY", g.math("MULTIPLY", sy, -1.0), px), pz, 0.0),
                  g.combine_xyz(g.math("MULTIPLY", sy, -1.0), 0.0, 0.0), (0.0, 0.0, 1.0), g.combine_xyz(0.0, sy, 0.0)),
            "Z": (g.combine_xyz(g.math("MULTIPLY", sz, px), py, 0.0), g.combine_xyz(sz, 0.0, 0.0), (0.0, 1.0, 0.0),
                  g.combine_xyz(0.0, 0.0, sz)),
        }
        for axis, (uv0, t, b, n) in frames.items():
            g.link(_finish_uv(g, gin, uv0, angle, offset), gout.inputs["UV " + axis])
            g.link(t, gout.inputs["T " + axis])
            g.link(g.combine_xyz(*b), gout.inputs["B " + axis])
            g.link(n, gout.inputs["N " + axis])
        # weights = |n|^k normalised; k from the blend width (0.02 -> 50: nearly hard, 1 -> 1: very soft)
        k = g.math("DIVIDE", 1.0, g.math("MAXIMUM", gin.outputs["Blend"], 0.02))
        wx, wy, wz = (g.math("POWER", a, k) for a in (ax, ay, az))
        total = g.math("MAXIMUM", g.math("ADD", g.math("ADD", wx, wy), wz), 1e-8)
        g.link(g.vmath("SCALE", g.combine_xyz(wx, wy, wz), scale=g.math("DIVIDE", 1.0, total)), gout.inputs["Weights"])
    else:
        # one-hot weights for the dominant axis
        wx = g.math("MULTIPLY", g.math("SUBTRACT", 1.0, g.math("LESS_THAN", ax, ay)),
                    g.math("SUBTRACT", 1.0, g.math("LESS_THAN", ax, az)))
        wy = g.math("MULTIPLY", g.math("SUBTRACT", 1.0, wx), g.math("SUBTRACT", 1.0, g.math("LESS_THAN", ay, az)))
        wz = g.math("SUBTRACT", g.math("SUBTRACT", 1.0, wx), wy)
        wsx, wsy, wsz = g.math("MULTIPLY", wx, sx), g.math("MULTIPLY", wy, sy), g.math("MULTIPLY", wz, sz)
        t = g.combine_xyz(g.math("SUBTRACT", wsz, wsy), wsx, 0.0)
        b = g.combine_xyz(0.0, wz, g.math("ADD", wx, wy))
        n = g.combine_xyz(wsx, wsy, wsz)
        uv0 = g.combine_xyz(g.vmath("DOT_PRODUCT", position, t), g.vmath("DOT_PRODUCT", position, b), 0.0)
        g.link(_finish_uv(g, gin, uv0, angle, offset), gout.inputs["UV"])
        g.link(t, gout.inputs["T"])
        g.link(b, gout.inputs["B"])
        g.link(n, gout.inputs["N"])
    g.link(normal, gout.inputs["Normal"])
    g.link(angle, gout.inputs["Angle"])
    g.link(random_color, gout.inputs["Random"])
    return tree


def _uv_coords_group():
    """Node group for UV-mapped sets: metre UVs -> tile UVs with the same rotation/offset controls."""
    name = "HS UV Coords"
    if name in bpy.data.node_groups:
        return bpy.data.node_groups[name]
    ins = (("UV", "NodeSocketVector", (0.0, 0.0, 0.0)),) + _COORD_INPUTS[:-1]
    outs = (("UV", "NodeSocketVector"), ("Angle", "NodeSocketFloat"), ("Random", "NodeSocketColor"))
    tree, g, gin, gout = new_group(name, "ShaderNodeTree", ins, outs)
    angle, offset, random_color = _random_and_angle(g, gin)
    g.link(_finish_uv(g, gin, gin.outputs["UV"], angle, offset), gout.inputs["UV"])
    g.link(angle, gout.inputs["Angle"])
    g.link(random_color, gout.inputs["Random"])
    return tree


def _tangent_normal_group():
    """Node group: tangent-space normal-map colour + projection frame -> vector in the frame's space.

    Whiteout blend against the surface normal, so it is right on slanted and curved faces too.
    Output is not normalised (the caller sums the three projections first).
    """
    name = "HS Tangent Normal"
    if name in bpy.data.node_groups:
        return bpy.data.node_groups[name]
    vec = "NodeSocketVector"
    tree, g, gin, gout = new_group(name, "ShaderNodeTree", (
        ("Color", "NodeSocketColor", (0.5, 0.5, 1.0, 1.0)), ("T", vec), ("B", vec), ("N", vec), ("Normal", vec),
        ("Angle", "NodeSocketFloat", 0.0), ("Strength", "NodeSocketFloat", 1.0)), (("Vector", vec),))
    tx, ty, tz = g.separate_xyz(g.vmath("MULTIPLY_ADD", gin.outputs["Color"], (2.0, 2.0, 2.0), c=(-1.0, -1.0, -1.0)))
    tx = g.math("MULTIPLY", tx, gin.outputs["Strength"])
    ty = g.math("MULTIPLY", ty, gin.outputs["Strength"])
    cos_a, sin_a = g.math("COSINE", gin.outputs["Angle"]), g.math("SINE", gin.outputs["Angle"])
    rx = g.math("SUBTRACT", g.math("MULTIPLY", tx, cos_a), g.math("MULTIPLY", ty, sin_a))
    ry = g.math("ADD", g.math("MULTIPLY", tx, sin_a), g.math("MULTIPLY", ty, cos_a))
    a = g.math("ADD", rx, g.vmath("DOT_PRODUCT", gin.outputs["Normal"], gin.outputs["T"]))
    b = g.math("ADD", ry, g.vmath("DOT_PRODUCT", gin.outputs["Normal"], gin.outputs["B"]))
    c = g.math("MULTIPLY", tz, g.math("MAXIMUM", g.vmath("DOT_PRODUCT", gin.outputs["Normal"], gin.outputs["N"]), 0.0))
    total = g.vmath("ADD", g.vmath("ADD", g.vmath("SCALE", gin.outputs["T"], scale=a),
                                   g.vmath("SCALE", gin.outputs["B"], scale=b)),
                    g.vmath("SCALE", gin.outputs["N"], scale=c))
    g.link(total, gout.inputs["Vector"])
    return tree


def _rotate_tangent_color_group():
    """Node group: rotate a tangent-space normal colour's XY by an angle (for rotated UV lookups)."""
    name = "HS Rotate Tangent Color"
    if name in bpy.data.node_groups:
        return bpy.data.node_groups[name]
    tree, g, gin, gout = new_group(name, "ShaderNodeTree", (
        ("Color", "NodeSocketColor", (0.5, 0.5, 1.0, 1.0)), ("Angle", "NodeSocketFloat", 0.0)),
        (("Color", "NodeSocketColor"),))
    tx, ty, tz = g.separate_xyz(g.vmath("MULTIPLY_ADD", gin.outputs["Color"], (2.0, 2.0, 2.0), c=(-1.0, -1.0, -1.0)))
    cos_a, sin_a = g.math("COSINE", gin.outputs["Angle"]), g.math("SINE", gin.outputs["Angle"])
    rx = g.math("SUBTRACT", g.math("MULTIPLY", tx, cos_a), g.math("MULTIPLY", ty, sin_a))
    ry = g.math("ADD", g.math("MULTIPLY", tx, sin_a), g.math("MULTIPLY", ty, cos_a))
    g.link(g.vmath("MULTIPLY_ADD", g.combine_xyz(rx, ry, tz), (0.5, 0.5, 0.5), c=(0.5, 0.5, 0.5)), gout.inputs["Color"])
    return tree


class Projection:
    """Texture coordinates for one layer: created by :func:`make_projection`, used by :func:`sample_map`.

    ``kind`` is ``"uv"``, ``"hard"`` (box, dominant axis) or ``"soft"`` (box, three blended lookups);
    ``node`` is the coordinate group node, whose inputs (Tile, Rotation, Random Offset ...) can still be
    changed or driven afterwards; ``random`` is a per-object random colour socket.
    """

    def __init__(self, kind, space, node, uv_map):
        self.kind = kind
        self.space = space
        self.node = node
        self.uv_map = uv_map
        self.random = node.outputs["Random"]
        self.angle = node.outputs["Angle"]


def make_projection(g, projection="box", space="world", tile_m=DEFAULT_TILE_M, rotation_deg=0.0,
                    random_offset=0.0, random_rotation_deg=0.0, random_flip=False, per_island=False, seed=0.0,
                    blend=BOX_BLEND_DEFAULT, uv_map="UVMap"):
    """Create the texture-coordinate nodes for a layer. Returns a :class:`Projection`.

    Args:
        g: the material's :class:`Graph`.
        projection: ``"box"`` (no UVs needed) or ``"uv"`` (mesh UVs in metres).
        space: ``"world"`` or ``"object"`` for box projections (see the notes above this section).
        tile_m: metres covered by one repeat, a number or ``(u, v)``.
        rotation_deg: turn the texture counter-clockwise on every face (90 swaps grain direction).
        random_offset: 0..1, per-object random shift as a fraction of a tile. Use 1 for boards and
            sheets (every piece cut from a different place); keep 0 where pieces must line up.
        random_rotation_deg: per-object random turn of +/- this many degrees.
        random_flip: turn a random half of the objects by 180 degrees (keeps wood grain direction).
        per_island: also randomise per mesh island (Cycles "Random Per Island"), for many boards joined
            into one mesh.
        seed: decorrelates two layers that use the same randoms.
        blend: box only; 0 = dominant-axis projection (one lookup per map), 0.05-0.5 = blended triplanar
            (three lookups per map).
        uv_map: UV layer name for ``"uv"``.
    """
    tile = (float(tile_m), float(tile_m)) if not hasattr(tile_m, "__len__") else (float(tile_m[0]), float(tile_m[1]))
    common_inputs = {
        "Tile": (tile[0], tile[1], 1.0), "Rotation": math.radians(rotation_deg),
        "Random Offset": float(random_offset), "Random Rotation": math.radians(random_rotation_deg),
        "Random Flip": 1.0 if random_flip else 0.0, "Island Random": 1.0 if per_island else 0.0,
        "Seed": float(seed),
    }
    if projection == "uv":
        uv = g.node("ShaderNodeUVMap", uv_map=uv_map)
        node = g.group(_uv_coords_group(), UV=uv.outputs["UV"], **common_inputs)
        return Projection("uv", "uv", node, uv_map)
    if projection != "box":
        raise ValueError("projection must be 'box' or 'uv', not %r" % (projection,))
    if space not in ("world", "object"):
        raise ValueError("space must be 'world' or 'object', not %r" % (space,))
    soft = blend > 0.0
    node = g.group(_coords_group(space, soft), **common_inputs)
    if soft:
        node.inputs["Blend"].default_value = float(blend)
    return Projection("soft" if soft else "hard", space, node, None)


def _image_node(g, image, uv, label):
    n = g.node("ShaderNodeTexImage", label=label, interpolation="Linear", extension="REPEAT", projection="FLAT")
    n.image = image
    g.link(uv, n.inputs["Vector"])
    return n


def sample_map(g, proj, path, colorspace=NONCOLOR, label=None):
    """Sample an image through a projection; returns the colour output socket.

    One Image Texture node for ``"uv"`` and hard box projections, three blended ones for soft box.
    """
    image = load_image(path, colorspace)
    label = label or os.path.basename(path)
    if proj.kind in ("uv", "hard"):
        return _image_node(g, image, proj.node.outputs["UV"], label).outputs["Color"]
    wx, wy, wz = g.separate_xyz(proj.node.outputs["Weights"])
    total = None
    for axis, w in (("X", wx), ("Y", wy), ("Z", wz)):
        lookup = _image_node(g, image, proj.node.outputs["UV " + axis], label + " " + axis)
        part = g.vmath("SCALE", lookup.outputs["Color"], scale=w)
        total = part if total is None else g.vmath("ADD", total, part)
    return total


def sample_normal(g, proj, path, strength=1.0, displaced=False, label=None):
    """Sample a tangent-space OpenGL normal map through a projection; returns a world-space normal socket.

    For ``"uv"`` projections this is a Normal Map node (``base = ORIGINAL`` when ``displaced``, the
    Blender 5.x option that applies the map relative to the undisplaced surface so it does not add up
    with true displacement). For box projections the three tangent frames are rebuilt from the
    projection axes (whiteout blend).
    """
    image = load_image(path, NONCOLOR)
    label = label or os.path.basename(path)
    if proj.kind == "uv":
        color = _image_node(g, image, proj.node.outputs["UV"], label).outputs["Color"]
        color = g.group(_rotate_tangent_color_group(), Color=color, Angle=proj.angle).outputs["Color"]
        nm = g.node("ShaderNodeNormalMap", space="TANGENT", uv_map=proj.uv_map)
        nm.convention = "OPENGL"  # 5.x: the node converts DirectX maps itself when told
        nm.base = "ORIGINAL" if displaced else "DISPLACED"
        g.set(nm.inputs["Strength"], strength)
        g.link(color, nm.inputs["Color"])
        return nm.outputs["Normal"]
    group = _tangent_normal_group()
    out = proj.node.outputs
    if proj.kind == "hard":
        color = _image_node(g, image, out["UV"], label).outputs["Color"]
        total = g.group(group, Color=color, T=out["T"], B=out["B"], N=out["N"], Normal=out["Normal"],
                        Angle=out["Angle"], Strength=strength).outputs["Vector"]
    else:
        wx, wy, wz = g.separate_xyz(out["Weights"])
        total = None
        for axis, w in (("X", wx), ("Y", wy), ("Z", wz)):
            color = _image_node(g, image, out["UV " + axis], label + " " + axis).outputs["Color"]
            part = g.group(group, Color=color, T=out["T " + axis], B=out["B " + axis], N=out["N " + axis],
                           Normal=out["Normal"], Angle=out["Angle"], Strength=strength).outputs["Vector"]
            part = g.vmath("SCALE", part, scale=w)
            total = part if total is None else g.vmath("ADD", total, part)
    total = g.vmath("NORMALIZE", total)
    if proj.space == "object":
        vt = g.node("ShaderNodeVectorTransform", vector_type="NORMAL", convert_from="OBJECT", convert_to="WORLD")
        g.link(total, vt.inputs["Vector"])
        total = g.vmath("NORMALIZE", vt.outputs["Vector"])
    return total


def pbr_layer(g, source, projection="box", space="world", tile_m=None, tile_scale=1.0, rotation_deg=0.0,
              random_offset=0.0, random_rotation_deg=0.0, random_flip=False, per_island=False, seed=0.0,
              blend=BOX_BLEND_DEFAULT, uv_map="UVMap", res=None, displaced=False, normal_strength=1.0,
              displacement_scale=1.0, tint=None, hsv=None, random_tint=None, roughness_scale=1.0,
              roughness_offset=0.0, metallic=None, use_ao=True, use_height=True):
    """Add the nodes of one Poly Haven PBR set to a material graph. Returns a :class:`Layer`.

    Args:
        g: the material's :class:`Graph`.
        source: asset role/id (``"walls.earth_render"``, ``"clay_plaster"``) or a :class:`TextureSet`.
        projection, space, rotation_deg, random_*, per_island, seed, blend, uv_map: see
            :func:`make_projection`.
        tile_m: metres per repeat; ``None`` takes the scan's real size from the manifest
            (``tile_size_m``), so texel density is physically right by default.
        tile_scale: multiplier on the tile size (1.3 = 30 % larger features).
        res: texture resolution (``"2k"``, ``"4k"``); default best on disk.
        displaced: True when the material will use true displacement (affects how the normal is built).
        normal_strength: scales the normal map's tilt (0 = flat).
        displacement_scale: multiplier on the set's measured relief (``displacement_scale_m``).
        tint: RGB multiplied into the diffuse (grade a tan plaster towards ochre).
        hsv: ``(hue_shift, saturation, value)`` with hue_shift in -0.5..0.5 turns, 1 = unchanged for the others.
        random_tint: ``(hue, saturation, value)`` amplitudes of a per-object random variation, e.g.
            ``(0.01, 0.1, 0.15)`` so no two boards share a tone.
        roughness_scale, roughness_offset: ``roughness * scale + offset``.
        metallic: constant override; ``None`` uses the set's metalness map or 0.
        use_ao / use_height: skip those lookups when not needed.
    """
    ts = texture_set(source, res=res)
    tile = ts.tile_size_m if tile_m is None else tile_m
    tile = (float(tile), float(tile)) if not hasattr(tile, "__len__") else (float(tile[0]), float(tile[1]))
    tile = (tile[0] * tile_scale, tile[1] * tile_scale)
    proj = make_projection(g, projection, space, tile, rotation_deg, random_offset, random_rotation_deg,
                           random_flip, per_island, seed, blend, uv_map)
    layer = Layer(name=ts.id)
    maps = ts.maps

    if "diffuse" in maps:
        color = sample_map(g, proj, maps["diffuse"], "sRGB", ts.id + " diffuse")
    else:
        color = (0.5, 0.5, 0.5, 1.0)
    if tint is not None:
        color = g.mix(1.0, color, tuple(tint)[:3] + (1.0,), "RGBA", blend="MULTIPLY")
    if hsv is not None or random_tint is not None:
        h, s, v = hsv if hsv is not None else (0.0, 1.0, 1.0)
        hue, sat, val = 0.5 + h, s, v
        if random_tint is not None:
            r1, r2, r3 = g.separate_xyz(proj.random)
            hue = g.math("MULTIPLY_ADD", g.math("SUBTRACT", r1, 0.5), 2.0 * random_tint[0], 0.5 + h)
            sat = g.math("MULTIPLY_ADD", g.math("SUBTRACT", r2, 0.5), 2.0 * random_tint[1], s)
            val = g.math("MULTIPLY_ADD", g.math("SUBTRACT", r3, 0.5), 2.0 * random_tint[2], v)
        node = g.node("ShaderNodeHueSaturation")
        g.set(node.inputs["Hue"], hue)
        g.set(node.inputs["Saturation"], sat)
        g.set(node.inputs["Value"], val)
        g.set(node.inputs["Color"], color)
        color = node.outputs["Color"]
    layer.color = color

    rough = metal = ao = None
    if "arm" in maps:  # one lookup: R = AO, G = roughness, B = metalness
        sep = g.node("ShaderNodeSeparateColor", mode="RGB")
        g.set(sep.inputs["Color"], sample_map(g, proj, maps["arm"], NONCOLOR, ts.id + " arm"))
        ao, rough, metal = sep.outputs[0], sep.outputs[1], sep.outputs[2]
        if "maps" in ts.entry and "metalness" not in ts.entry["maps"]:
            metal = None  # the manifest says the set is a dielectric: its blue channel is just black
    else:
        if "roughness" in maps:
            rough = sample_map(g, proj, maps["roughness"], NONCOLOR, ts.id + " rough")
        if "ao" in maps and use_ao:
            ao = sample_map(g, proj, maps["ao"], NONCOLOR, ts.id + " ao")
        if "metalness" in maps:
            metal = sample_map(g, proj, maps["metalness"], NONCOLOR, ts.id + " metal")
    if rough is None:
        rough = 0.6
    if roughness_scale != 1.0 or roughness_offset != 0.0:
        rough = g.math("MULTIPLY_ADD", rough, roughness_scale, roughness_offset, clamp=True)
    layer.roughness = rough
    layer.metallic = metallic if metallic is not None else (metal if metal is not None else 0.0)
    layer.ao = ao if use_ao else None

    if "displacement" in maps and use_height:
        raw = sample_map(g, proj, maps["displacement"], NONCOLOR, ts.id + " disp")
        layer.height = g.math("MULTIPLY", g.math("SUBTRACT", raw, ts.displacement_mid),
                              ts.displacement_scale_m * displacement_scale)
    if "normal_gl" in maps and normal_strength > 0.0:
        if proj.kind == "uv" or not displaced:
            layer.normal = sample_normal(g, proj, maps["normal_gl"], normal_strength, displaced, ts.id + " normal")
            layer.normal_original = proj.kind == "uv" and displaced
        # box projection + true displacement: no normal map; Cycles derives the shading normal from the
        # height itself (displacement method BOTH), which is exact and cannot double up.
    return layer


def mix_layers(g, base, top, mask, height_blend=0.0, height_range_m=0.01, softness=0.15, top_offset_m=0.0,
               blend_height=True):
    """Blend two layers channel by channel. ``mask`` = 0 shows ``base``, 1 shows ``top``.

    Args:
        mask: a 0..1 socket from one of the ``mask_*`` helpers (or a constant).
        height_blend: 0 = plain cross-fade. Above 0 the transition follows the relief: where the top
            layer's height is above the base's it wins earlier, so plaster breaks off along its own
            cracks and dirt settles into the low spots instead of fading uniformly. 0.3-1.0 is useful.
        height_range_m: height difference in metres that counts as "fully higher" for ``height_blend``.
        softness: width of the transition once height blending is on (smaller = crisper edge).
        top_offset_m: raises (+) or sinks (-) the top layer's height, e.g. +0.008 for a render coat
            standing proud of the brick it covers.
        blend_height: False keeps the base layer's height (the top layer only stains: colour, roughness,
            AO). Required when ``mask`` contains :func:`mask_ao` and the material uses true displacement:
            the AO node is stochastic, and through the height it turns the whole surface to grit.

    Returns a new :class:`Layer`.
    """
    top_height = top.height
    if top_offset_m and top_height is not None:
        top_height = g.math("ADD", top_height, float(top_offset_m))
    factor = mask
    if height_blend > 0.0 and base.height is not None and top_height is not None:
        delta = g.math("DIVIDE", g.math("SUBTRACT", top_height, base.height), float(height_range_m), clamp=False)
        delta = g.math("MULTIPLY", g.math("MINIMUM", g.math("MAXIMUM", delta, -1.0), 1.0), float(height_blend))
        spread = g.math("MULTIPLY_ADD", mask, 1.0 + 2.0 * height_blend, -height_blend)
        factor = g.map_range(g.math("ADD", spread, delta), 0.5 - softness, 0.5 + softness, 0.0, 1.0,
                             interpolation="SMOOTHSTEP")
    out = Layer(name="%s+%s" % (base.name, top.name))
    out.color = g.mix(factor, base.color, top.color, "RGBA")
    out.roughness = g.mix(factor, base.roughness, top.roughness, "FLOAT")
    if (isinstance(base.metallic, (int, float)) and isinstance(top.metallic, (int, float))
            and base.metallic == top.metallic):
        out.metallic = base.metallic
    else:
        out.metallic = g.mix(factor, base.metallic, top.metallic, "FLOAT")
    if base.ao is not None or top.ao is not None:
        out.ao = g.mix(factor, 1.0 if base.ao is None else base.ao, 1.0 if top.ao is None else top.ao, "FLOAT")
    if not blend_height:
        out.height = base.height
    elif base.height is not None or top_height is not None:
        out.height = g.mix(factor, 0.0 if base.height is None else base.height,
                           0.0 if top_height is None else top_height, "FLOAT")
    if base.normal is not None or top.normal is not None:
        geo_normal = None
        if base.normal is None or top.normal is None:
            geo_normal = g.node("ShaderNodeNewGeometry").outputs["Normal"]
        out.normal = g.vmath("NORMALIZE", g.mix(factor, base.normal if base.normal is not None else geo_normal,
                                                top.normal if top.normal is not None else geo_normal, "VECTOR"))
        out.normal_original = base.normal_original and top.normal_original
    return out


def detiled_layer(g, source, patch_m=None, second_scale=1.31, second_rotation_deg=180.0, softness=0.1,
                  height_blend=0.5, macro_value=0.0, macro_scale_m=None, seed=0.0, **layer_options):
    """A PBR set with its visible repetition broken up, for surfaces several tiles wide. Returns a Layer.

    A 2 m scan repeated along a 6 m wall reads as wallpaper. This samples the set twice (the second
    lookup larger by ``second_scale`` and turned by ``second_rotation_deg``, so its repeats never line up
    with the first) and mixes the two through a world-space noise mask, following the relief so the seam
    runs along cracks rather than through them. The images are shared, so memory does not grow; shading
    costs about twice the texture lookups.

    Args:
        source: asset role/id or :class:`TextureSet`.
        patch_m: size of the patches taken from each lookup; default 0.8 x the tile size.
        second_scale: size ratio of the second lookup (keep it irrational-looking: 1.31, 0.77 ...).
        second_rotation_deg: 180 keeps directional features (grain, courses, drips) the right way up;
            use 90 or an odd angle only for isotropic sets (dirt, plaster without drips).
        softness: half-width of the patch edges in noise units.
        height_blend: see :func:`mix_layers`; 0 = plain cross-fade.
        macro_value: +/- brightness variation at ``macro_scale_m`` (default 2.5 x the tile size), e.g.
            0.08, which hides what repetition is left when seen from far away.
        seed: different numbers give different patch layouts.
        layer_options: everything :func:`pbr_layer` takes (projection, space, tile_m, tint, res,
            displaced ...).
    """
    ts = texture_set(source, res=layer_options.get("res"))
    tile = layer_options.get("tile_m") or ts.tile_size_m
    tile = float(tile[0] if hasattr(tile, "__len__") else tile) * layer_options.get("tile_scale", 1.0)
    space = layer_options.get("space", "world")
    first = pbr_layer(g, ts, seed=seed, **layer_options)
    second_options = dict(layer_options)
    second_options["tile_scale"] = layer_options.get("tile_scale", 1.0) * second_scale
    second_options["rotation_deg"] = layer_options.get("rotation_deg", 0.0) + second_rotation_deg
    second = pbr_layer(g, ts, seed=seed + 17.0, **second_options)
    mask = mask_noise(g, scale_m=patch_m or 0.8 * tile, threshold=0.5, softness=softness, detail=2.0,
                      distortion=0.6, space=space, seed=seed + 3.0)
    layer = mix_layers(g, first, second, mask, height_blend=height_blend,
                       height_range_m=max(ts.displacement_scale_m * 0.5, 1e-4), softness=0.2)
    layer.name = ts.id
    if macro_value > 0.0:
        macro = mask_noise(g, scale_m=macro_scale_m or 2.5 * tile, threshold=0.5, softness=0.35, detail=3.0,
                           space=space, seed=seed + 9.0)
        gain = g.map_range(macro, 0.0, 1.0, 1.0 - macro_value, 1.0 + macro_value)
        layer.color = g.vmath("SCALE", layer.color, scale=gain)
    return layer


def finish_material(mat, g, layer, displacement="bump", ao_strength=0.5, bump_strength=0.0, specular=0.5,
                    alpha=None, backface_culling=False):
    """Wire a layer into a Principled BSDF and set the material's displacement method.

    Args:
        displacement:
            ``"bump"``  no geometry change; the normal map (or, lacking one, the height as bump) shades
            the relief. Cheapest; right for anything not seen close or in silhouette.
            ``"both"``  true displacement of the vertices plus per-pixel shading normals for what the
            mesh is too coarse to hold (Material.displacement_method = 'BOTH'). The object needs enough
            vertices: call :func:`add_adaptive_subdivision`. This is the mode for hero surfaces.
            ``"true"``  displacement only (``'DISPLACEMENT'``); needs micro-polygon dicing to look as
            sharp as ``"both"`` and is rarely worth it.
        ao_strength: how much of the set's AO map is multiplied into the colour (0..1). Path tracing
            computes real occlusion; a little baked AO still helps crevices the bump cannot shadow.
        bump_strength: extra bump from the height on top of the normal map in ``"bump"`` mode (0 = none).
        specular: Principled "Specular IOR Level" (0.5 = physically plain dielectric).
        alpha: optional 0..1 socket/constant for cut-outs.

    Blender 5.x: ``displacement_method`` lives on the Material (not ``material.cycles``); there is no
    experimental feature set any more.
    """
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    color = layer.color
    if layer.ao is not None and ao_strength > 0.0:
        shade = g.math("MULTIPLY_ADD", layer.ao, ao_strength, 1.0 - ao_strength)
        color = g.vmath("SCALE", color, scale=shade) if isinstance(color, bpy.types.NodeSocket) else color
    g.set(bsdf.inputs["Base Color"], color)
    g.set(bsdf.inputs["Roughness"], layer.roughness)
    g.set(bsdf.inputs["Metallic"], layer.metallic)
    bsdf.inputs["Specular IOR Level"].default_value = float(specular)
    if alpha is not None:
        g.set(bsdf.inputs["Alpha"], alpha)
    out = g.node("ShaderNodeOutputMaterial")
    g.link(bsdf.outputs["BSDF"], out.inputs["Surface"])

    if displacement not in ("bump", "both", "true"):
        raise ValueError("displacement must be 'bump', 'both' or 'true', not %r" % (displacement,))
    normal = layer.normal
    if displacement == "bump":
        if layer.height is not None and (normal is None or bump_strength > 0.0):
            bump = g.node("ShaderNodeBump")
            bump.inputs["Strength"].default_value = 1.0 if normal is None else float(bump_strength)
            bump.inputs["Distance"].default_value = 1.0  # height is already in metres
            g.set(bump.inputs["Height"], layer.height)
            g.set(bump.inputs["Normal"], normal)
            normal = bump.outputs["Normal"]
        g.set(bsdf.inputs["Normal"], normal)
        mat.displacement_method = "BUMP"
    else:
        if layer.height is None:
            raise ValueError("material %r: displacement=%r needs a height map" % (mat.name, displacement))
        disp = g.node("ShaderNodeDisplacement", space="WORLD")  # WORLD: metres regardless of object scale
        g.set(disp.inputs["Height"], layer.height)
        disp.inputs["Midlevel"].default_value = 0.0
        disp.inputs["Scale"].default_value = 1.0
        g.link(disp.outputs["Displacement"], out.inputs["Displacement"])
        if normal is not None and layer.normal_original:
            g.set(bsdf.inputs["Normal"], normal)
        mat.displacement_method = "BOTH" if displacement == "both" else "DISPLACEMENT"
    mat.use_backface_culling = bool(backface_culling)
    return bsdf


def pbr_material(name, source, displacement="bump", ao_strength=0.5, bump_strength=0.0, **layer_options):
    """One-call Principled material from a Poly Haven PBR set. Returns the Material.

    ``layer_options`` are those of :func:`pbr_layer` (projection, space, tile_m, rotation_deg,
    random_offset, random_tint, tint, res ...). ``displacement`` is ``"bump"``, ``"both"`` or ``"true"``
    (see :func:`finish_material`); for the last two give the object fine geometry with
    :func:`add_adaptive_subdivision`.
    """
    mat, g = new_material(name)
    layer = pbr_layer(g, source, displaced=displacement != "bump", **layer_options)
    finish_material(mat, g, layer, displacement=displacement, ao_strength=ao_strength, bump_strength=bump_strength)
    return mat


def simple_material(name, color=(0.5, 0.5, 0.5), roughness=0.6, metallic=0.0, emission=None, emission_strength=1.0):
    """Plain Principled material without textures (stage floors, placeholders, emissive cards)."""
    mat, g = new_material(name)
    bsdf = g.node("ShaderNodeBsdfPrincipled")
    bsdf.inputs["Base Color"].default_value = tuple(color)[:3] + (1.0,)
    bsdf.inputs["Roughness"].default_value = float(roughness)
    bsdf.inputs["Metallic"].default_value = float(metallic)
    if emission is not None:
        bsdf.inputs["Emission Color"].default_value = tuple(emission)[:3] + (1.0,)
        bsdf.inputs["Emission Strength"].default_value = float(emission_strength)
    out = g.node("ShaderNodeOutputMaterial")
    g.link(bsdf.outputs["BSDF"], out.inputs["Surface"])
    return mat


# -- masks: every helper returns a 0..1 float socket living in the given material graph ---------------


def _mask_position(g, space):
    if space == "world":
        return g.node("ShaderNodeNewGeometry").outputs["Position"]
    return g.node("ShaderNodeTexCoord").outputs["Object"]


def mask_noise(g, scale_m=1.0, threshold=0.5, softness=0.1, detail=5.0, roughness=0.6, distortion=0.0,
               space="world", seed=0.0, per_object=False):
    """Blotchy procedural mask (fractal noise). 1 where the noise exceeds ``threshold``.

    Args:
        scale_m: size of the largest blotches in metres.
        threshold: 0..1; higher = less coverage (0.5 covers about half).
        softness: half-width of the edge in noise units (0.02 = crisp flakes, 0.3 = soft drift).
        detail, roughness, distortion: Noise Texture controls (octaves, octave weight, warp).
        space: ``"world"`` (pattern continues across pieces) or ``"object"``.
        seed: different numbers give unrelated patterns.
        per_object: add the object's random number to the seed (each instance gets its own pattern).
    """
    noise = g.node("ShaderNodeTexNoise", noise_dimensions="4D", normalize=True)
    g.link(_mask_position(g, space), noise.inputs["Vector"])
    w = float(seed) * 13.7
    if per_object:
        w = g.math("MULTIPLY_ADD", g.node("ShaderNodeObjectInfo").outputs["Random"], 100.0, w)
    g.set(noise.inputs["W"], w)
    noise.inputs["Scale"].default_value = 1.0 / max(scale_m, 1e-6)
    noise.inputs["Detail"].default_value = float(detail)
    noise.inputs["Roughness"].default_value = float(roughness)
    noise.inputs["Distortion"].default_value = float(distortion)
    return g.map_range(socket(noise.outputs, "Fac"), threshold - softness, threshold + softness, 0.0, 1.0,
                       interpolation="SMOOTHSTEP")


def mask_vertex_color(g, attribute="Col", channel="R"):
    """Mask painted or generated into a colour attribute. ``channel`` is ``"R"``, ``"G"``, ``"B"`` or ``"A"``."""
    node = g.node("ShaderNodeVertexColor", layer_name=attribute)
    if channel == "A":
        return node.outputs["Alpha"]
    sep = g.node("ShaderNodeSeparateColor", mode="RGB")
    g.link(node.outputs["Color"], sep.inputs["Color"])
    return sep.outputs["RGB".index(channel)]


def mask_attribute(g, name):
    """Mask from a float attribute on the mesh (a vertex group written with :func:`set_vertex_weights`
    is NOT visible to shaders; use :func:`set_float_attribute` or a colour attribute)."""
    return g.node("ShaderNodeAttribute", attribute_type="GEOMETRY", attribute_name=name).outputs["Factor"]


def mask_pointiness(g, mode="edges", start=0.02, end=0.12):
    """Curvature mask from Cycles' Pointiness (per vertex, so it needs some mesh density).

    ``mode="edges"`` is 1 on convex edges and corners (worn paint, chipped plaster, polished wood);
    ``mode="cavities"`` is 1 in concave creases (dirt, moss). ``start``/``end`` are the distances from the
    flat value 0.5 where the mask begins and saturates.

    NOT for an object that has :func:`add_adaptive_subdivision` (so not for anything with true
    displacement): in this build Pointiness is garbage on a mesh Cycles dices itself. Measured on a flat
    wall, bump or displaced: the "edges" mask is 1 on 97-100 % of the interior instead of only along the
    rim, in a pattern that changes with the mesh. Use :func:`bake_edge_mask` + :func:`mask_attribute`.
    """
    pointiness = g.node("ShaderNodeNewGeometry").outputs["Pointiness"]
    if mode == "edges":
        return g.map_range(pointiness, 0.5 + start, 0.5 + end, 0.0, 1.0, interpolation="SMOOTHSTEP")
    if mode == "cavities":
        return g.map_range(pointiness, 0.5 - start, 0.5 - end, 0.0, 1.0, interpolation="SMOOTHSTEP")
    raise ValueError("mode must be 'edges' or 'cavities'")


def mask_ao(g, distance_m=0.25, samples=8, power=1.0, inside=False, only_local=False):
    """Ray-traced occlusion mask: 1 in corners and where surfaces meet within ``distance_m``.

    This is the "dirt where things touch" mask (wall base behind a drum, under eaves, inside joints).
    It traces ``samples`` short rays per shading point, so it costs render time; keep ``distance_m``
    small. ``inside=True`` detects convex edges instead. ``only_local`` ignores other objects.
    """
    node = g.node("ShaderNodeAmbientOcclusion", samples=int(samples), inside=bool(inside), only_local=bool(only_local))
    node.inputs["Distance"].default_value = float(distance_m)
    occluded = g.math("SUBTRACT", 1.0, node.outputs["AO"], clamp=True)
    return g.math("POWER", occluded, float(power)) if power != 1.0 else occluded


def mask_height(g, z_min=0.0, z_max=0.5, noise_scale_m=0.4, noise_amount=0.35, seed=0.0):
    """Height-above-ground gradient: 1 at and below world ``z_min``, fading to 0 at ``z_max`` (metres).

    The edge is broken up by noise (``noise_amount`` as a fraction of the band, ``noise_scale_m`` its
    size) so splash-back dirt and rising damp do not end in a ruler line.
    """
    position = g.node("ShaderNodeNewGeometry").outputs["Position"]
    _x, _y, z = g.separate_xyz(position)
    if noise_amount > 0.0:
        noise = g.node("ShaderNodeTexNoise", noise_dimensions="4D", normalize=True)
        g.link(position, noise.inputs["Vector"])
        noise.inputs["W"].default_value = float(seed) * 7.3
        noise.inputs["Scale"].default_value = 1.0 / max(noise_scale_m, 1e-6)
        noise.inputs["Detail"].default_value = 4.0
        z = g.math("ADD", z, g.math("MULTIPLY", g.math("SUBTRACT", socket(noise.outputs, "Fac"), 0.5),
                                    2.0 * noise_amount * (z_max - z_min)))
    return g.map_range(z, z_min, z_max, 1.0, 0.0, interpolation="SMOOTHSTEP")


def mask_slope(g, flat_deg=20.0, steep_deg=60.0):
    """1 on upward-facing surfaces (within ``flat_deg`` of horizontal), 0 beyond ``steep_deg``:
    where dust, sand and leaves settle."""
    normal = g.node("ShaderNodeNewGeometry").outputs["Normal"]
    _x, _y, up = g.separate_xyz(normal)
    return g.map_range(up, math.cos(math.radians(steep_deg)), math.cos(math.radians(flat_deg)), 0.0, 1.0,
                       interpolation="SMOOTHSTEP")


def mask_combine(g, a, b, op="MULTIPLY"):
    """Combine two masks: ``"MULTIPLY"`` (both), ``"MAXIMUM"`` (either), ``"MINIMUM"``, ``"ADD"``,
    ``"SUBTRACT"`` (a without b), ``"SCREEN"`` (soft either). The result is clamped to 0..1."""
    if op == "SCREEN":
        return g.math("SUBTRACT", 1.0, g.math("MULTIPLY", g.math("SUBTRACT", 1.0, a), g.math("SUBTRACT", 1.0, b)),
                      clamp=True)
    return g.math(op, a, b, clamp=True)


def mask_levels(g, mask, low=0.0, high=1.0, invert=False):
    """Remap a mask so ``low`` becomes 0 and ``high`` becomes 1 (smoothstep), optionally inverted."""
    out = g.map_range(mask, low, high, 0.0, 1.0, interpolation="SMOOTHSTEP")
    return g.math("SUBTRACT", 1.0, out, clamp=True) if invert else out


def add_adaptive_subdivision(obj, edge_length_m=0.01, pixel_size=None, simple=True):
    """Give an object render-time micro-geometry for true displacement (Cycles adaptive subdivision).

    Blender 5.x: this is a property of the Subdivision Surface modifier (``use_adaptive_subdivision``,
    ``adaptive_space``, ``adaptive_object_edge_length`` / ``adaptive_pixel_size``); the modifier must be
    last in the stack and no experimental feature set is needed. The scene-wide ``cycles.dicing_rate``
    multiplies every object's size (see :func:`setup_cycles`).

    Args:
        edge_length_m: target micro-polygon edge in metres (object space). Camera independent, so
            memory is predictable and the mesh is identical from every camera. 0.01 = 1 cm.
        pixel_size: if given, dice to this many pixels on screen instead (fine near the camera, coarse
            far away; off-screen parts get coarser by ``offscreen_dicing_scale``).
        simple: True keeps the shape (linear subdivision); False rounds it (Catmull-Clark).

    Returns the modifier. Triangle count is about ``2 * area / edge^2``.
    """
    for m in list(obj.modifiers):
        if m.type == "SUBSURF" and m.use_adaptive_subdivision:
            obj.modifiers.remove(m)
    mod = obj.modifiers.new("hs_adaptive_subdivision", "SUBSURF")
    mod.subdivision_type = "SIMPLE" if simple else "CATMULL_CLARK"
    mod.levels = 0
    mod.render_levels = 1
    mod.use_adaptive_subdivision = True
    if pixel_size is not None:
        mod.adaptive_space = "PIXEL"
        mod.adaptive_pixel_size = float(pixel_size)
    else:
        mod.adaptive_space = "OBJECT"
        mod.adaptive_object_edge_length = float(edge_length_m)
    return mod


# ------------------------------------------------------------------------------------------------ geometry


def get_collection(name, parent=None, scene=None):
    """Return the collection called ``name``, creating it under ``parent`` (default: the scene root)."""
    coll = bpy.data.collections.get(name)
    if coll is None:
        coll = bpy.data.collections.new(name)
        (parent.children if parent is not None else _scene(scene).collection.children).link(coll)
    return coll


def link_object(obj, collection=None, scene=None):
    """Put ``obj`` in exactly one collection (a Collection, a name, or ``None`` for the scene root)."""
    if isinstance(collection, str):
        collection = get_collection(collection, scene=scene)
    target = collection or _scene(scene).collection
    for c in list(obj.users_collection):
        if c != target:
            c.objects.unlink(obj)
    if obj.name not in target.objects:
        target.objects.link(obj)
    return obj


def object_from_bmesh(name, bm, collection=None, smooth_angle_deg=None):
    """Turn a bmesh into a new mesh object (the bmesh is freed). Optionally smooth-by-angle."""
    mesh = bpy.data.meshes.new(name)
    bm.normal_update()
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(name, mesh)
    link_object(obj, collection)
    if smooth_angle_deg is not None:
        shade_smooth_by_angle(obj, smooth_angle_deg)
    return obj


def shade_smooth_by_angle(obj, angle_deg=35.0, weighted=False):
    """Smooth shading with edges sharper than ``angle_deg`` kept hard.

    Blender 4.1+ removed ``mesh.use_auto_smooth``; the replacement that needs no modifier and no
    operator is ``mesh.shade_smooth()`` followed by ``mesh.set_sharp_from_angle(angle=radians)``, which
    writes the ``sharp_edge`` attribute. Call it again after editing the mesh.

    ``weighted=True`` additionally writes face-area-weighted custom normals (what the Weighted Normal
    modifier does): on a bevelled box the big faces then shade perfectly flat and the whole normal
    turn happens inside the bevel, which is what makes a bevel catch a highlight like a real worn edge.
    Use it for every bevelled hard-surface piece that is not displaced.
    """
    mesh = obj.data
    mesh.shade_smooth()
    mesh.set_sharp_from_angle(angle=math.radians(angle_deg))
    if weighted:
        cos_limit = math.cos(math.radians(angle_deg))
        polys = mesh.polygons
        faces_of_vertex = [[] for _ in mesh.vertices]
        for poly in polys:
            for vi in poly.vertices:
                faces_of_vertex[vi].append(poly.index)
        normals = [None] * len(mesh.loops)
        for poly in polys:
            n0 = poly.normal
            for li in poly.loop_indices:
                total = Vector((0.0, 0.0, 0.0))
                for fi in faces_of_vertex[mesh.loops[li].vertex_index]:
                    other = polys[fi]
                    if other.normal.dot(n0) >= cos_limit - 1e-6:
                        total += other.normal * other.area
                normals[li] = total.normalized() if total.length_squared > 0.0 else n0.copy()
        mesh.normals_split_custom_set(normals)
    mesh.update()


def box_unwrap(obj, uv_name="UVMap"):
    """Write a UV map in METRES by box projection of the mesh's local coordinates.

    Each face is projected along its dominant normal axis with the same frames as the ``"box"`` material
    projection, so a ``projection="uv"`` material on this map looks like ``projection="box",
    space="object"``, but survives joining pieces with different orientations into one mesh. Object
    scale is not included: apply the scale first.
    """
    mesh = obj.data
    uv = mesh.uv_layers.get(uv_name) or mesh.uv_layers.new(name=uv_name)
    verts = mesh.vertices
    for poly in mesh.polygons:
        n = poly.normal
        ax, ay, az = abs(n.x), abs(n.y), abs(n.z)
        for li in poly.loop_indices:
            p = verts[mesh.loops[li].vertex_index].co
            if ax >= ay and ax >= az:
                uv.data[li].uv = (p.y if n.x >= 0.0 else -p.y, p.z)
            elif ay >= az:
                uv.data[li].uv = (-p.x if n.y >= 0.0 else p.x, p.z)
            else:
                uv.data[li].uv = (p.x if n.z >= 0.0 else -p.x, p.y)
    return uv


def make_box(name, size=(1.0, 1.0, 1.0), anchor=(0, 0, 0), bevel=0.004, bevel_segments=2, max_edge_m=None,
             jitter=0.0, warp=0.0, warp_scale_m=0.6, seed=0, uv=True, smooth_angle_deg=60.0, collection=None):
    """Bevelled box with slight hand-made irregularity: the basic brick of every modelled piece.

    Args:
        size: ``(x, y, z)`` in metres.
        anchor: where the object origin sits on the box, -1/0/+1 per axis: ``(0, 0, 0)`` centre,
            ``(0, 0, -1)`` centre of the bottom face, ``(-1, -1, -1)`` the minimum corner,
            ``(-1, 0, 0)`` the middle of the -X end (a board that starts at its origin).
        bevel: edge bevel width in metres (0 = razor sharp: avoid, nothing real has such edges;
            2-6 mm for sawn timber, 10-30 mm for plastered masonry). Clamped to 45 % of the thinnest side.
        bevel_segments: 1 = chamfer, 2-3 = rounded.
        max_edge_m: add edge loops so no edge is longer than this (needed for ``warp``/``jitter`` to bend
            long faces, and for vertex-colour or pointiness detail). ``None`` = no extra loops.
        jitter: per-vertex random offset in metres (0.5-2 mm roughens edges just enough).
        warp: amplitude in metres of a smooth low-frequency bend of the whole shape (noise with features
            of ``warp_scale_m``): makes long edges not-quite-straight.
        seed: random seed (same seed, same box).
        uv: write a box-projected UV map in metres (see :func:`box_unwrap`).
        smooth_angle_deg: edges sharper than this stay hard; softer ones (the bevel) are shaded round with
            face-area-weighted normals, so the big faces stay flat (see :func:`shade_smooth_by_angle`).

    Returns the new object (mesh in local coordinates, unrotated: long boards should be made along X).
    """
    sx, sy, sz = (float(v) for v in size)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    bmesh.ops.scale(bm, vec=(sx, sy, sz), verts=bm.verts)
    half = Vector((sx, sy, sz)) * 0.5
    if max_edge_m:
        for axis, length in enumerate((sx, sy, sz)):
            cuts = int(math.ceil(length / max_edge_m)) - 1
            for i in range(cuts):
                co = Vector((0.0, 0.0, 0.0))
                co[axis] = -half[axis] + length * (i + 1) / (cuts + 1)
                no = Vector((0.0, 0.0, 0.0))
                no[axis] = 1.0
                bmesh.ops.bisect_plane(bm, geom=bm.verts[:] + bm.edges[:] + bm.faces[:], plane_co=co, plane_no=no,
                                       dist=1e-6)
    bevel = min(float(bevel), 0.45 * min(sx, sy, sz))
    if bevel > 0.0:
        eps = 1e-5

        def on_faces(v):
            return sum(1 for a in range(3) if abs(abs(v.co[a]) - half[a]) < eps)

        edges = [e for e in bm.edges if on_faces(e.verts[0]) >= 2 and on_faces(e.verts[1]) >= 2 and sum(
            1 for a in range(3) if abs(abs(e.verts[0].co[a]) - half[a]) < eps and abs(
                e.verts[0].co[a] - e.verts[1].co[a]) < eps) >= 2]
        bmesh.ops.bevel(bm, geom=edges, offset=bevel, offset_type="OFFSET", segments=int(bevel_segments),
                        profile=0.5, affect="EDGES", clamp_overlap=True)
    if warp > 0.0 or jitter > 0.0:
        rng = random.Random(seed)
        shift = Vector((rng.uniform(-100.0, 100.0), rng.uniform(-100.0, 100.0), rng.uniform(-100.0, 100.0)))
        for v in bm.verts:
            if warp > 0.0:
                v.co += mnoise.noise_vector(v.co / warp_scale_m + shift) * warp
            if jitter > 0.0:
                v.co += Vector((rng.uniform(-1, 1), rng.uniform(-1, 1), rng.uniform(-1, 1))) * jitter
    offset = Vector((-anchor[0] * half.x, -anchor[1] * half.y, -anchor[2] * half.z))
    bmesh.ops.translate(bm, vec=offset, verts=bm.verts)
    obj = object_from_bmesh(name, bm, collection)
    if bevel > 0.0:
        shade_smooth_by_angle(obj, smooth_angle_deg, weighted=True)
    if uv:
        box_unwrap(obj)
    return obj


def make_board(name, length, width, thickness, bevel=0.003, bow=0.0, crook=0.0, twist_deg=0.0, defects=0.0,
               jitter=0.0008, seed=0, anchor=(-1, 0, 0), collection=None):
    """A sawn board or post running along local +X, never perfectly straight.

    Args:
        length, width, thickness: metres along X, Y, Z.
        bow: sag of the middle along Z in metres (flat-wise bend); ``crook``: the same along Y (edge-wise).
        twist_deg: rotation of the far end about X relative to the near end.
        defects: 0..1 shortcut: picks seeded random bow, crook and twist of realistic size for old
            air-dried timber (1 = up to ~6 mm bow and 2.5 degrees twist per metre) on top of the explicit ones.
        jitter: per-vertex roughness in metres.
        anchor: origin position as in :func:`make_box`; the default puts it at the middle of the -X end.

    UVs are in metres with U along the board, so a ``projection="uv"`` wood material has its grain
    along the length (use ``rotation_deg=90`` if the scan's grain runs along V).
    """
    rng = random.Random(seed)
    if defects > 0.0:
        bow += rng.uniform(-1.0, 1.0) * 0.006 * length * defects
        crook += rng.uniform(-1.0, 1.0) * 0.003 * length * defects
        twist_deg += rng.uniform(-1.0, 1.0) * 2.5 * length * defects
    obj = make_box(name, (length, width, thickness), anchor=(0, 0, 0), bevel=bevel, bevel_segments=2,
                   max_edge_m=max(0.15, min(0.3, length / 6.0)) if (bow or crook or twist_deg or jitter) else None,
                   jitter=jitter, seed=seed, uv=True, collection=collection)
    mesh = obj.data
    half = length * 0.5
    for v in mesh.vertices:
        t = v.co.x / half if half > 0.0 else 0.0  # -1..1 along the board
        bend = 1.0 - t * t  # parabola: 0 at the ends, 1 in the middle
        angle = math.radians(twist_deg) * (t * 0.5 + 0.5)
        y, z = v.co.y, v.co.z
        v.co.y = y * math.cos(angle) - z * math.sin(angle) + crook * bend
        v.co.z = y * math.sin(angle) + z * math.cos(angle) - bow * bend
        v.co.x += -anchor[0] * half
        v.co.y += -anchor[1] * width * 0.5
        v.co.z += -anchor[2] * thickness * 0.5
    mesh.update()
    if bevel > 0.0:
        shade_smooth_by_angle(obj, 60.0, weighted=True)
    return obj


def make_ground(name="ground", size=(40.0, 40.0), cell_m=0.5, height_fn=None, collection=None):
    """Flat or gently modelled ground grid in the XY plane, centred on the origin, with metre UVs.

    Args:
        size: ``(x, y)`` extent in metres.
        cell_m: grid spacing; this is the resolution of ``height_fn``, of vertex weights for scattering
            and of vertex colours. True displacement adds its own finer geometry at render time.
        height_fn: optional ``f(x, y) -> z`` in metres (ruts, mounds, the slope away from the house).
    """
    nx = max(1, int(round(size[0] / cell_m)))
    ny = max(1, int(round(size[1] / cell_m)))
    bm = bmesh.new()
    bmesh.ops.create_grid(bm, x_segments=nx, y_segments=ny, size=0.5)
    bmesh.ops.scale(bm, vec=(size[0], size[1], 1.0), verts=bm.verts)
    if height_fn is not None:
        for v in bm.verts:
            v.co.z = float(height_fn(v.co.x, v.co.y))
    obj = object_from_bmesh(name, bm, collection)
    obj.data.shade_smooth()
    box_unwrap(obj)
    return obj


def apply_modifiers(obj, keep_adaptive_subdivision=True):
    """Bake the modifier stack into the mesh without operators or a window.

    The object is evaluated through the dependency graph (viewport settings: a Subdivision modifier
    uses its ``levels``, not ``render_levels``) and its mesh replaced by the result. Adaptive-subdivision
    modifiers are render-time only and are kept on the stack unless ``keep_adaptive_subdivision`` is False.
    Geometry-Nodes instances are not realised by this (add a Realize Instances node if you need them).
    """
    kept = []
    for m in obj.modifiers:
        if keep_adaptive_subdivision and m.type == "SUBSURF" and m.use_adaptive_subdivision:
            kept.append({"type": m.subdivision_type, "space": m.adaptive_space, "pixel": m.adaptive_pixel_size,
                         "edge": m.adaptive_object_edge_length})
            m.show_viewport = False
    depsgraph = bpy.context.evaluated_depsgraph_get()
    depsgraph.update()
    evaluated = obj.evaluated_get(depsgraph)
    new_mesh = bpy.data.meshes.new_from_object(evaluated, preserve_all_data_layers=True, depsgraph=depsgraph)
    old_mesh = obj.data
    obj.modifiers.clear()
    obj.data = new_mesh
    new_mesh.name = old_mesh.name
    if old_mesh.users == 0:
        bpy.data.meshes.remove(old_mesh)
    for k in kept:
        add_adaptive_subdivision(obj, edge_length_m=k["edge"], pixel_size=k["pixel"] if k["space"] == "PIXEL" else None,
                                 simple=k["type"] == "SIMPLE")
    return obj


def apply_transform(obj, location=True, rotation=True, scale=True):
    """Bake the object's transform into its mesh (no operator). Needed before box-unwrapping scaled pieces."""
    loc, rot, scl = obj.matrix_basis.decompose()
    m = Matrix.Identity(4)
    if scale:
        m = Matrix.Diagonal(scl).to_4x4() @ m
    if rotation:
        m = rot.to_matrix().to_4x4() @ m
    if location:
        m = Matrix.Translation(loc) @ m
    obj.data.transform(m)
    obj.data.update()
    obj.matrix_basis = (Matrix.Translation(Vector((0, 0, 0)) if location else loc)
                        @ (Matrix.Identity(4) if rotation else rot.to_matrix().to_4x4())
                        @ (Matrix.Identity(4) if scale else Matrix.Diagonal(scl).to_4x4()))
    return obj


def join_objects(objects, name=None):
    """Join mesh objects into the first one (materials, UVs, attributes and world positions are kept).

    Uses ``bpy.ops.object.join`` under ``context.temp_override``, which works headless. Returns the
    joined object. Per-object randomness is lost by joining: use ``per_island=True`` in the material.
    """
    objects = [o for o in objects if o is not None]
    if not objects:
        raise ValueError("join_objects: nothing to join")
    target = objects[0]
    if len(objects) > 1:
        with bpy.context.temp_override(object=target, active_object=target, selected_objects=objects,
                                       selected_editable_objects=objects):
            bpy.ops.object.join()
    if name:
        target.name = name
        target.data.name = name
    return target


def instance_object(obj, name=None, location=(0, 0, 0), rotation_deg=(0, 0, 0), scale=(1, 1, 1), collection=None):
    """Linked duplicate: a new object sharing ``obj``'s mesh (and so its memory in Cycles).

    Each instance gets its own Object Info > Random, which is what the materials' per-object variation
    reads. ``rotation_deg`` is XYZ Euler in degrees; ``scale`` a number or a triple.
    """
    inst = bpy.data.objects.new(name or obj.name + ".inst", obj.data)
    inst.location = location
    inst.rotation_euler = Euler([math.radians(a) for a in rotation_deg], "XYZ")
    inst.scale = (scale, scale, scale) if not hasattr(scale, "__len__") else scale
    for m in obj.modifiers:
        if m.type == "SUBSURF" and m.use_adaptive_subdivision:
            add_adaptive_subdivision(inst, edge_length_m=m.adaptive_object_edge_length,
                                     pixel_size=m.adaptive_pixel_size if m.adaptive_space == "PIXEL" else None,
                                     simple=m.subdivision_type == "SIMPLE")
    if collection is None and obj.users_collection:
        collection = obj.users_collection[0]
    link_object(inst, collection)
    return inst


def instance_collection(collection, name=None, location=(0, 0, 0), rotation_deg=(0, 0, 0), scale=(1, 1, 1),
                        parent_collection=None):
    """Place a whole collection as one instance (an empty with ``instance_collection``): modular pieces,
    a dressed table, a tree. The source collection can be hidden with :func:`hide_collection`."""
    empty = bpy.data.objects.new(name or collection.name + ".inst", None)
    empty.instance_type = "COLLECTION"
    empty.instance_collection = collection
    empty.location = location
    empty.rotation_euler = Euler([math.radians(a) for a in rotation_deg], "XYZ")
    empty.scale = (scale, scale, scale) if not hasattr(scale, "__len__") else scale
    link_object(empty, parent_collection)
    return empty


def hide_collection(collection, scene=None, hide=True):
    """Exclude a collection from the view layer (so it is not rendered itself) while its contents stay
    usable as instance sources for :func:`instance_collection` and :func:`scatter_on_surface`."""
    scene = _scene(scene)

    def find(layer_collection):
        if layer_collection.collection == collection:
            return layer_collection
        for child in layer_collection.children:
            hit = find(child)
            if hit is not None:
                return hit
        return None

    for view_layer in scene.view_layers:
        lc = find(view_layer.layer_collection)
        if lc is not None:
            lc.exclude = bool(hide)


def set_color_attribute(obj, name="Col", value=(1.0, 1.0, 1.0, 1.0), domain="POINT"):
    """Create/overwrite a colour attribute and make it the render colour.

    ``value`` is an RGBA tuple, or a function ``f(position: Vector, normal: Vector) -> (r, g, b, a)`` of
    the local vertex position and normal (``domain="POINT"``; ``"CORNER"`` also works and calls the
    function per face corner). Materials read it with :func:`mask_vertex_color`.
    """
    mesh = obj.data
    attr = mesh.color_attributes.get(name)
    if attr is not None and (attr.domain != domain or attr.data_type != "FLOAT_COLOR"):
        mesh.color_attributes.remove(attr)
        attr = None
    if attr is None:
        attr = mesh.color_attributes.new(name=name, type="FLOAT_COLOR", domain=domain)
    if callable(value):
        if domain == "POINT":
            for v in mesh.vertices:
                attr.data[v.index].color = tuple(value(v.co, v.normal))
        else:
            for loop in mesh.loops:
                v = mesh.vertices[loop.vertex_index]
                attr.data[loop.index].color = tuple(value(v.co, v.normal))
    else:
        flat = [float(c) for c in value] * len(attr.data)
        attr.data.foreach_set("color", flat)
    mesh.color_attributes.active_color = attr
    mesh.color_attributes.render_color_index = list(mesh.color_attributes).index(attr)
    mesh.update()
    return attr


def set_float_attribute(obj, name, value=1.0, domain="POINT"):
    """Create/overwrite a float attribute (visible to shaders via :func:`mask_attribute` and to
    Geometry Nodes by name). ``value`` is a number or ``f(position, normal) -> float`` per vertex."""
    mesh = obj.data
    attr = mesh.attributes.get(name)
    if attr is not None and (attr.domain != domain or attr.data_type != "FLOAT"):
        mesh.attributes.remove(attr)
        attr = None
    if attr is None:
        attr = mesh.attributes.new(name=name, type="FLOAT", domain=domain)
    if callable(value):
        values = [float(value(v.co, v.normal)) for v in mesh.vertices]
    else:
        values = [float(value)] * len(attr.data)
    attr.data.foreach_set("value", values)
    mesh.update()
    return attr


def set_vertex_weights(obj, group_name, value=1.0):
    """Create/overwrite a vertex group. ``value`` is a number or ``f(position, normal) -> 0..1``.

    Geometry Nodes sees a vertex group as a named float attribute, so this is the usual density map
    for :func:`scatter_on_surface`; Cycles shaders do not see vertex groups.
    """
    group = obj.vertex_groups.get(group_name) or obj.vertex_groups.new(name=group_name)
    for v in obj.data.vertices:
        w = float(value(v.co, v.normal)) if callable(value) else float(value)
        group.add([v.index], max(0.0, min(1.0, w)), "REPLACE")
    return group


def bake_edge_mask(obj, name="edge", mode="edges", start=0.02, end=0.09):
    """Bake a curvature mask of the mesh AS IT IS NOW into a float attribute. Returns the attribute name.

    The replacement of :func:`mask_pointiness` for objects with adaptive subdivision / true displacement,
    where Cycles' own Pointiness is unusable (see there). This one is computed once from the base mesh,
    survives render-time dicing and displacement, and is read with ``mask_attribute(g, name)``. It is
    interpolated across the faces, so like Pointiness it reaches as far from an edge as the next vertex
    ring (``max_edge_m`` of :func:`make_box`); multiply it with a :func:`mask_noise` for a ragged border.
    Call it after the mesh has its final shape (bevel, warp).

    Args:
        mode: ``"edges"`` = 1 on convex edges and corners (chipped plaster, worn paint);
            ``"cavities"`` = 1 in concave creases.
        start, end: curvature where the mask begins and saturates. The curvature of a vertex is the mean,
            over its edges, of how far each neighbour drops below the vertex' tangent plane per unit
            length (0 on a flat, about 0.1 on the bevel loops of a box, 0.2-0.3 at its corners).
    """
    if mode not in ("edges", "cavities"):
        raise ValueError("mode must be 'edges' or 'cavities'")
    mesh = obj.data
    verts = mesh.vertices
    total = [0.0] * len(verts)
    count = [0] * len(verts)
    for edge in mesh.edges:
        a, b = edge.vertices
        d = verts[b].co - verts[a].co
        length = d.length
        if length < 1e-9:
            continue
        d /= length
        total[a] -= verts[a].normal.dot(d)
        total[b] += verts[b].normal.dot(d)
        count[a] += 1
        count[b] += 1
    sign = 1.0 if mode == "edges" else -1.0
    span = max(end - start, 1e-9)
    values = []
    for t, c in zip(total, count):
        x = min(1.0, max(0.0, (sign * t / max(c, 1) - start) / span))
        values.append(x * x * (3.0 - 2.0 * x))
    attr = mesh.attributes.get(name)
    if attr is not None and (attr.domain != "POINT" or attr.data_type != "FLOAT"):
        mesh.attributes.remove(attr)
        attr = None
    if attr is None:
        attr = mesh.attributes.new(name=name, type="FLOAT", domain="POINT")
    attr.data.foreach_set("value", values)
    mesh.update()
    return name


def world_bounds(objects):
    """World-space ``(min: Vector, max: Vector)`` of some objects, following instanced collections."""
    lo = Vector((1e18, 1e18, 1e18))
    hi = Vector((-1e18, -1e18, -1e18))

    def grow(obj, matrix):
        if obj.type == "EMPTY" and obj.instance_collection is not None:
            for child in obj.instance_collection.all_objects:
                grow(child, matrix @ child.matrix_world)
            return
        if obj.type not in ("MESH", "CURVE", "SURFACE", "FONT", "META"):
            return
        for corner in obj.bound_box:
            p = matrix @ Vector(corner)
            for i in range(3):
                lo[i] = min(lo[i], p[i])
                hi[i] = max(hi[i], p[i])

    bpy.context.view_layer.update()
    for o in objects:
        grow(o, o.matrix_world)
    if lo.x > hi.x:
        return Vector((-0.5, -0.5, 0.0)), Vector((0.5, 0.5, 1.0))
    return lo, hi


# ---------------------------------------------------------------------------------------------- scattering


def set_modifier_input(modifier, name, value):
    """Set an input of a Geometry Nodes modifier by its interface name.

    Blender 5.3 moved modifier inputs to ``modifier.properties.inputs.<identifier>.value`` (the old
    ``modifier["Socket_2"] = ...`` raises "this type doesn't support IDProperties"); both are tried.
    """
    item = next((i for i in modifier.node_group.interface.items_tree
                 if i.item_type == "SOCKET" and i.in_out == "INPUT" and i.name == name), None)
    if item is None:
        raise KeyError("modifier %r has no input %r" % (modifier.name, name))
    props = getattr(modifier, "properties", None)
    if props is not None and hasattr(props, "inputs"):
        getattr(props.inputs, item.identifier).value = value
    else:
        modifier[item.identifier] = value
    return item.identifier


def _scatter_group():
    """Geometry-Nodes group "HS Scatter": points on a surface object -> instances of a collection."""
    name = "HS Scatter"
    if name in bpy.data.node_groups:
        return bpy.data.node_groups[name]
    f, i, v = "NodeSocketFloat", "NodeSocketInt", "NodeSocketVector"
    tree, g, gin, gout = new_group(name, "GeometryNodeTree", (
        ("Geometry", "NodeSocketGeometry"), ("Surface", "NodeSocketObject"), ("Instances", "NodeSocketCollection"),
        ("Density", f, 10.0), ("Density Attribute", "NodeSocketString"), ("Use Attribute", "NodeSocketBool", False),
        ("Min Distance", f, 0.0), ("Seed", i, 0), ("Scale Min", f, 0.8), ("Scale Max", f, 1.2),
        ("Yaw", f, math.tau), ("Tilt", f, 0.08), ("Align To Normal", f, 0.0), ("Sink", f, 0.0),
    ), (("Geometry", "NodeSocketGeometry"),))
    tree.is_modifier = True
    surface = g.node("GeometryNodeObjectInfo", transform_space="RELATIVE")
    g.link(gin.outputs["Surface"], surface.inputs["Object"])
    attr = g.node("GeometryNodeInputNamedAttribute", data_type="FLOAT")
    g.link(gin.outputs["Density Attribute"], attr.inputs["Name"])
    use = g.node("GeometryNodeSwitch", input_type="FLOAT")
    g.link(gin.outputs["Use Attribute"], use.inputs["Switch"])
    use.inputs["False"].default_value = 1.0
    g.link(attr.outputs["Attribute"], use.inputs["True"])
    weight = use.outputs["Output"]

    def distribute(method):
        n = g.node("GeometryNodeDistributePointsOnFaces", distribute_method=method)
        g.link(surface.outputs["Geometry"], n.inputs["Mesh"])
        g.link(gin.outputs["Seed"], n.inputs["Seed"])
        # the surface normal travels with the points as an attribute, so either branch can feed the rest
        keep = g.node("GeometryNodeStoreNamedAttribute", data_type="FLOAT_VECTOR", domain="POINT")
        g.link(n.outputs["Points"], keep.inputs["Geometry"])
        keep.inputs["Name"].default_value = "hs_normal"
        g.link(n.outputs["Normal"], keep.inputs["Value"])
        return n, keep.outputs["Geometry"]

    rand, rand_points = distribute("RANDOM")
    g.link(g.math("MULTIPLY", gin.outputs["Density"], weight), rand.inputs["Density"])
    poisson, poisson_points = distribute("POISSON")
    g.link(gin.outputs["Min Distance"], poisson.inputs["Distance Min"])
    g.link(gin.outputs["Density"], poisson.inputs["Density Max"])
    g.link(weight, poisson.inputs["Density Factor"])
    pick = g.node("GeometryNodeSwitch", input_type="GEOMETRY")
    g.link(g.math("GREATER_THAN", gin.outputs["Min Distance"], 0.0), pick.inputs["Switch"])
    g.link(rand_points, pick.inputs["False"])
    g.link(poisson_points, pick.inputs["True"])
    normal = g.node("GeometryNodeInputNamedAttribute", data_type="FLOAT_VECTOR")
    normal.inputs["Name"].default_value = "hs_normal"

    def seeded(salt):
        n = g.node("FunctionNodeIntegerMath", operation="ADD")
        g.link(gin.outputs["Seed"], n.inputs[0])
        n.inputs[1].default_value = salt
        return n.outputs[0]

    def rnd(lo, hi, salt):
        n = g.node("FunctionNodeRandomValue", data_type="FLOAT")
        g.set(n.inputs["Min"], lo)
        g.set(n.inputs["Max"], hi)
        g.link(seeded(salt), n.inputs["Seed"])
        return n.outputs["Value"]

    yaw = rnd(0.0, gin.outputs["Yaw"], 11)
    neg_tilt = g.math("MULTIPLY", gin.outputs["Tilt"], -1.0)
    tilt_x = rnd(neg_tilt, gin.outputs["Tilt"], 23)
    tilt_y = rnd(neg_tilt, gin.outputs["Tilt"], 37)
    euler = g.node("FunctionNodeEulerToRotation")
    g.link(g.combine_xyz(tilt_x, tilt_y, yaw), euler.inputs["Euler"])
    align = g.node("FunctionNodeAlignRotationToVector", axis="Z", pivot_axis="AUTO")
    g.link(euler.outputs["Rotation"], align.inputs["Rotation"])
    g.link(gin.outputs["Align To Normal"], align.inputs["Factor"])
    g.link(normal.outputs["Attribute"], align.inputs["Vector"])
    scale = rnd(gin.outputs["Scale Min"], gin.outputs["Scale Max"], 53)
    index = g.node("FunctionNodeRandomValue", data_type="INT")
    index.inputs["Min"].default_value = 0
    index.inputs["Max"].default_value = 100000
    g.link(seeded(71), index.inputs["Seed"])

    source = g.node("GeometryNodeCollectionInfo", transform_space="ORIGINAL")
    g.link(gin.outputs["Instances"], source.inputs["Collection"])
    source.inputs["Separate Children"].default_value = True
    source.inputs["Reset Children"].default_value = True
    inst = g.node("GeometryNodeInstanceOnPoints")
    g.link(pick.outputs["Output"], inst.inputs["Points"])
    g.link(source.outputs["Instances"], inst.inputs["Instance"])
    inst.inputs["Pick Instance"].default_value = True
    g.link(index.outputs["Value"], inst.inputs["Instance Index"])
    g.link(align.outputs["Rotation"], inst.inputs["Rotation"])
    g.link(scale, inst.inputs["Scale"])
    sink = g.node("GeometryNodeTranslateInstances")
    g.link(inst.outputs["Instances"], sink.inputs["Instances"])
    g.link(g.combine_xyz(0.0, 0.0, g.math("MULTIPLY", gin.outputs["Sink"], -1.0)), sink.inputs["Translation"])
    sink.inputs["Local Space"].default_value = True
    g.link(sink.outputs["Instances"], gout.inputs["Geometry"])
    return tree


def scatter_on_surface(surface, instances, density=10.0, density_attribute=None, seed=0, scale=(0.8, 1.2),
                       yaw_deg=360.0, tilt_deg=5.0, align_to_normal=0.0, min_distance=0.0, sink_m=0.0,
                       name="scatter", collection=None):
    """Scatter instances over a mesh with Geometry Nodes (grass tufts, stones, litter).

    The scatter lives on its own object (returned), which reads ``surface`` through an Object Info
    node, so the surface keeps its own modifier stack (adaptive subdivision must stay last there).
    Instances stay instances: Cycles stores each source mesh once.

    Args:
        surface: mesh object to scatter on.
        instances: a Collection (one of its direct children objects is picked at random per point,
            each used at its own origin), an object, or a list of objects.
        density: instances per square metre where the density attribute is 1.
        density_attribute: name of a vertex group or float attribute on ``surface`` scaling the density
            (0 = none there). See :func:`set_vertex_weights`.
        seed: integer seed.
        scale: ``(min, max)`` uniform random scale.
        yaw_deg: random rotation about the instance's up axis (360 = any direction).
        tilt_deg: random lean away from upright.
        align_to_normal: 0 = instances stand along world Z (plants), 1 = along the surface normal (stones).
        min_distance: > 0 switches to Poisson-disk sampling with this spacing in metres (no overlaps;
            ``density`` is then the maximum density).
        sink_m: push instances this far into the surface along their own up axis.

    Points are placed on the surface *before* render-time displacement, so on a displaced ground give
    plants a ``sink_m`` of about the displacement amplitude.
    """
    if isinstance(instances, bpy.types.Collection):
        source = instances
    else:
        objs = [instances] if isinstance(instances, bpy.types.Object) else list(instances)
        source = bpy.data.collections.new(name + "_sources")
        for o in objs:
            source.objects.link(o)
    mesh = bpy.data.meshes.new(name)
    host = bpy.data.objects.new(name, mesh)
    link_object(host, collection)
    mod = host.modifiers.new("hs_scatter", "NODES")
    mod.node_group = _scatter_group()
    set_modifier_input(mod, "Surface", surface)
    set_modifier_input(mod, "Instances", source)
    set_modifier_input(mod, "Density", float(density))
    set_modifier_input(mod, "Use Attribute", density_attribute is not None)
    set_modifier_input(mod, "Density Attribute", density_attribute or "")
    set_modifier_input(mod, "Min Distance", float(min_distance))
    set_modifier_input(mod, "Seed", int(seed))
    set_modifier_input(mod, "Scale Min", float(scale[0]))
    set_modifier_input(mod, "Scale Max", float(scale[1]))
    set_modifier_input(mod, "Yaw", math.radians(yaw_deg))
    set_modifier_input(mod, "Tilt", math.radians(tilt_deg))
    set_modifier_input(mod, "Align To Normal", float(align_to_normal))
    set_modifier_input(mod, "Sink", float(sink_m))
    return host


def count_instances(obj):
    """Number of instances an object generates (e.g. a scatter host), from the evaluated depsgraph."""
    depsgraph = bpy.context.evaluated_depsgraph_get()
    depsgraph.update()
    return sum(1 for inst in depsgraph.object_instances
               if inst.is_instance and inst.parent is not None and inst.parent.original == obj)


def scatter_python(surface, sources, count, weight_fn=None, seed=0, scale=(0.8, 1.2), yaw_deg=360.0, tilt_deg=5.0,
                   align_to_normal=0.0, sink_m=0.0, name="scatter", collection=None):
    """Fallback scatter without Geometry Nodes: ``count`` linked duplicates placed on random points of
    ``surface`` (area weighted, optionally thinned by ``weight_fn(position: Vector) -> 0..1`` in world
    space). Slower to build and heavier in the .blend than :func:`scatter_on_surface`, but every instance
    is an ordinary object that can be moved by hand; use it for a few dozen hero stones.

    Returns the list of new objects.
    """
    rng = random.Random(seed)
    mesh = surface.data
    mesh.calc_loop_triangles()
    matrix = surface.matrix_world
    tris = []
    total = 0.0
    for t in mesh.loop_triangles:
        a, b, c = (matrix @ mesh.vertices[i].co for i in t.vertices)
        area = (b - a).cross(c - a).length * 0.5
        if area > 0.0:
            total += area
            tris.append((total, a, b, c))
    coll = collection if isinstance(collection, bpy.types.Collection) else get_collection(collection or name)
    sources = [sources] if isinstance(sources, bpy.types.Object) else list(sources)
    out = []
    attempts = 0
    while len(out) < count and attempts < count * 50 and tris:
        attempts += 1
        pick = rng.uniform(0.0, total)
        lo, hi = 0, len(tris) - 1
        while lo < hi:
            mid = (lo + hi) // 2
            if tris[mid][0] < pick:
                lo = mid + 1
            else:
                hi = mid
        _acc, a, b, c = tris[lo]
        u, v = rng.random(), rng.random()
        if u + v > 1.0:
            u, v = 1.0 - u, 1.0 - v
        p = a + (b - a) * u + (c - a) * v
        if weight_fn is not None and rng.random() > weight_fn(p):
            continue
        normal = (b - a).cross(c - a).normalized()
        up = Vector((0.0, 0.0, 1.0)).lerp(normal, align_to_normal).normalized()
        rot = up.to_track_quat("Z", "Y") @ Euler((math.radians(rng.uniform(-tilt_deg, tilt_deg)),
                                                  math.radians(rng.uniform(-tilt_deg, tilt_deg)),
                                                  math.radians(rng.uniform(0.0, yaw_deg))), "XYZ").to_quaternion()
        src = rng.choice(sources)
        inst = bpy.data.objects.new("%s.%04d" % (name, len(out)), src.data)
        s = rng.uniform(scale[0], scale[1])
        inst.scale = (s, s, s)
        inst.rotation_euler = rot.to_euler()
        inst.location = p - (rot @ Vector((0.0, 0.0, sink_m)))
        coll.objects.link(inst)
        out.append(inst)
    return out


# -------------------------------------------------------------------------------------------------- camera


def look_at(obj, target, roll_deg=0.0):
    """Rotate a camera or lamp at its current location so its -Z axis points at ``target`` (Y up)."""
    direction = Vector(target) - obj.location
    quat = direction.to_track_quat("-Z", "Y")
    if roll_deg:
        quat = quat @ Euler((0.0, 0.0, math.radians(roll_deg)), "XYZ").to_quaternion()
    obj.rotation_euler = quat.to_euler()


def add_camera(scene=None, location=(6.0, -9.0, 1.7), target=(0.0, 0.0, 1.3), focal_mm=35.0, sensor_mm=36.0,
               fstop=None, focus_distance=None, name="Camera", make_active=True, clip=(0.05, 5000.0),
               shift=(0.0, 0.0), collection=None):
    """Add a perspective camera at ``location`` looking at ``target``.

    Args:
        focal_mm: focal length for a ``sensor_mm`` wide sensor (full frame 36 mm: 24 = wide establishing
            shot, 35 = natural, 50 = normal, 85 = detail).
        fstop: enables depth of field at this aperture (f/2.8 shallow ... f/11 deep); ``None`` = everything sharp.
        focus_distance: metres; ``None`` focuses on ``target``.
        shift: lens shift ``(x, y)`` as a fraction of the sensor width (y = 0.1 keeps verticals vertical
            while looking up at a roof).
        make_active: use it as the scene camera.

    Returns the camera object.
    """
    scene = _scene(scene)
    data = bpy.data.cameras.new(name)
    data.type = "PERSP"
    data.sensor_fit = "HORIZONTAL"
    data.sensor_width = float(sensor_mm)
    data.lens = float(focal_mm)
    data.clip_start, data.clip_end = clip
    data.shift_x, data.shift_y = shift
    obj = bpy.data.objects.new(name, data)
    obj.location = location
    link_object(obj, collection, scene)
    look_at(obj, target)
    if fstop is not None:
        data.dof.use_dof = True
        data.dof.aperture_fstop = float(fstop)
        data.dof.aperture_blades = 7
        distance_to_target = (Vector(target) - Vector(location)).length
        data.dof.focus_distance = float(focus_distance) if focus_distance else distance_to_target
    if make_active:
        scene.camera = obj
    return obj


# ---------------------------------------------------------------------------------------- compositor post

POST_GROUP = "HS Post"


def setup_post(scene=None, bloom=0.04, bloom_threshold=1.5, bloom_size=0.35, vignette=0.1, grain=0.025,
               distortion=0.0, dispersion=0.0, sharpen=0.0, seed=0):
    """Camera-like finishing in the compositor: lens distortion, bloom, vignette, grain.

    All of it happens in scene-linear before the view transform (AgX), like light in a lens. Pass 0 to
    switch an effect off; ``setup_post(scene, 0, vignette=0, grain=0)`` or :func:`clear_post` removes
    everything.

    Args:
        bloom: strength of the glow around highlights (0.02-0.08 is a clean lens, 0.2 a dirty one).
        bloom_threshold: scene-linear radiance above which pixels glow (sunlit white wall is about 1,
            a sun glint on iron 10+). Keep above 1 so diffuse surfaces do not haze over.
        bloom_size: 0..1 spread of the glow relative to the frame.
        vignette: fraction of light lost in the corners (0.1 = 0.15 stop, the most the art bible allows;
            0.2 = a third of a stop).
        grain: luminance grain amplitude relative to the pixel value (0.02-0.04 is fine film).
        distortion: barrel (+) / pincushion (-) lens distortion, -0.03..0.03 is realistic; costs a resample.
        dispersion: lateral chromatic aberration, 0.005-0.02.
        sharpen: 0..1 unsharp amount after everything else (0.1-0.2 counters the denoiser's softness).
        seed: grain pattern.

    Blender 5.x compositor API used here: the node tree is a ``CompositorNodeTree`` *node group* whose
    Group Output socket is the result (there is no Composite node); in 5.3 it is attached through
    ``scene.compositor_effects`` (``scene.compositing_node_group`` still works but is deprecated);
    node options are input sockets (Glare ``Type`` = "Bloom" ...); Math/Mix are the shader nodes;
    the compositor device must be CPU on a headless machine.

    Returns the node group.
    """
    scene = _scene(scene)
    clear_post(scene)
    tree, g, _gin, gout = new_group(POST_GROUP, "CompositorNodeTree", (), (("Image", "NodeSocketColor"),))
    layers = g.node("CompositorNodeRLayers")
    layers.scene = scene
    image = layers.outputs["Image"]

    if distortion or dispersion:
        lens = g.node("CompositorNodeLensdist")
        g.link(image, lens.inputs["Image"])
        lens.inputs["Type"].default_value = "Radial"
        lens.inputs["Distortion"].default_value = float(distortion)
        lens.inputs["Dispersion"].default_value = float(dispersion)
        lens.inputs["Fit"].default_value = True  # scale up so no empty border shows
        image = lens.outputs["Image"]

    if bloom > 0.0:
        glare = g.node("CompositorNodeGlare")
        g.link(image, glare.inputs["Image"])
        glare.inputs["Type"].default_value = "Bloom"
        glare.inputs["Quality"].default_value = "High"
        socket(glare.inputs, "Highlights Threshold").default_value = float(bloom_threshold)
        socket(glare.inputs, "Highlights Smoothness").default_value = 0.5
        socket(glare.inputs, "Clamp Highlights").default_value = True
        socket(glare.inputs, "Maximum Highlights").default_value = 50.0  # a raw sun disc must not white out the frame
        glare.inputs["Strength"].default_value = float(bloom)
        glare.inputs["Saturation"].default_value = 0.9
        glare.inputs["Size"].default_value = float(bloom_size)
        image = glare.outputs["Image"]

    if vignette > 0.0 or grain > 0.0:
        coords = g.node("CompositorNodeImageCoordinates")
        g.link(layers.outputs["Image"], coords.inputs["Image"])
    if vignette > 0.0:
        # "Normalized" runs 0..1 on both axes: r = 1 in the corners, natural cos^4-like falloff 1/(1+(k r)^2)^2
        centred = g.vmath("MULTIPLY_ADD", coords.outputs["Normalized"], (2.0, 2.0, 0.0), c=(-1.0, -1.0, 0.0))
        r2 = g.math("MULTIPLY", g.vmath("DOT_PRODUCT", centred, centred), 0.5)
        k2 = 1.0 / math.sqrt(max(1e-4, 1.0 - min(vignette, 0.95))) - 1.0
        falloff = g.math("DIVIDE", 1.0, g.math("POWER", g.math("MULTIPLY_ADD", r2, k2, 1.0), 2.0))
        image = g.mix(1.0, image, falloff, "RGBA", blend="MULTIPLY")
    if grain > 0.0:
        noise = g.node("ShaderNodeTexWhiteNoise", noise_dimensions="3D")
        pixel = g.vmath("ADD", coords.outputs["Pixel"], (0.0, 0.0, float(seed) * 17.0 + 3.0))
        g.link(pixel, noise.inputs["Vector"])
        soft = g.node("CompositorNodeBlur")  # a hair of blur clumps the noise like film, not sensor, grain
        g.link(noise.outputs["Value"], soft.inputs["Image"])
        soft.inputs["Size"].default_value = (1.0, 1.0)
        soft.inputs["Type"].default_value = "Gaussian"
        gain = g.math("MULTIPLY_ADD", g.math("SUBTRACT", soft.outputs["Image"], 0.5), 2.0 * 2.2 * grain, 1.0)
        image = g.mix(1.0, image, gain, "RGBA", blend="MULTIPLY")
    if sharpen > 0.0:
        sharp = g.node("CompositorNodeFilter")
        g.link(image, sharp.inputs["Image"])
        sharp.inputs["Type"].default_value = "Diamond Sharpen"
        socket(sharp.inputs, "Fac").default_value = float(sharpen)
        image = sharp.outputs["Image"]
    g.link(image, gout.inputs["Image"])

    scene.render.use_compositing = True
    scene.render.compositor_device = "CPU"
    effects = getattr(scene, "compositor_effects", None)
    if effects is not None:  # Blender 5.3+
        effect = effects.new(name=POST_GROUP)
        effect.node_group = tree
        effect.enable_for_render = True
    else:  # Blender 5.0 - 5.2
        scene.compositing_node_group = tree
    return tree


def clear_post(scene=None):
    """Remove the compositor effects/groups made by :func:`setup_post` (renders go straight to file)."""
    scene = _scene(scene)
    effects = getattr(scene, "compositor_effects", None)
    if effects is not None:
        for effect in list(effects):
            if effect.node_group is None or effect.node_group.name.startswith(POST_GROUP):
                effects.remove(effect)
    elif getattr(scene, "compositing_node_group", None) is not None:
        scene.compositing_node_group = None
    post_trees = [t for t in bpy.data.node_groups
                  if t.name.startswith(POST_GROUP) and t.bl_idname == "CompositorNodeTree"]
    for tree in post_trees:
        bpy.data.node_groups.remove(tree)


# ---------------------------------------------------------------------------------------- render and save


def render(scene=None, path=None, camera=None, exr_path=None, bit_depth=8, quiet=True):
    """Render the scene to ``path`` (PNG, sRGB, view transform applied) and report what it cost.

    Args:
        path: output ``.png`` (directories are created).
        camera: camera object to render from; ``None`` uses ``scene.camera``.
        exr_path: also save the same frame as a scene-linear half-float OpenEXR (no view transform),
            for regrading without re-rendering.
        bit_depth: 8 or 16 bit PNG.
        quiet: silence Cycles' per-sample progress lines on stdout.

    Returns a dict: ``path``, ``exr_path``, ``seconds`` (wall clock, including scene sync, dicing,
    denoising and compositing), ``peak_memory_mb`` (process peak so far), ``resolution``, ``samples``,
    ``threads``.
    """
    scene = _scene(scene)
    if camera is not None:
        scene.camera = camera
    if scene.camera is None:
        raise RuntimeError("render: the scene has no camera (use add_camera)")
    if path is None:
        raise ValueError("render: give an output path")
    path = os.path.abspath(path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    settings = scene.render.image_settings
    settings.media_type = "IMAGE"  # 5.x: choose the media type before the file format
    settings.file_format = "PNG"
    settings.color_mode = "RGB"
    settings.color_depth = "16" if int(bit_depth) == 16 else "8"
    settings.compression = 15
    scene.render.filepath = path
    scene.render.use_file_extension = False
    t0 = time.time()
    if quiet:
        _render_quiet(scene)
    else:
        bpy.ops.render.render(write_still=True, scene=scene.name)
    seconds = time.time() - t0
    if exr_path:
        exr_path = os.path.abspath(exr_path)
        os.makedirs(os.path.dirname(exr_path), exist_ok=True)
        settings.file_format = "OPEN_EXR"
        settings.color_mode = "RGB"
        settings.color_depth = "16"
        settings.exr_codec = "ZIP"
        bpy.data.images["Render Result"].save_render(exr_path, scene=scene)
        settings.file_format = "PNG"
        settings.color_depth = "16" if int(bit_depth) == 16 else "8"
    return {"path": path, "exr_path": exr_path, "seconds": seconds, "peak_memory_mb": peak_memory_mb(),
            "resolution": (scene.render.resolution_x * scene.render.resolution_percentage // 100,
                           scene.render.resolution_y * scene.render.resolution_percentage // 100),
            "samples": scene.cycles.samples, "threads": scene.render.threads}


def _render_quiet(scene):
    """Run the render with Cycles' progress output silenced."""
    with quiet_output():
        bpy.ops.render.render(write_still=True, scene=scene.name)


def save_blend(path, compress=True):
    """Save the session as a .blend with texture/HDRI paths stored relative to the file (``//...``).

    The file can then be moved together with the cache directory and opened in the Blender UI to
    inspect what a script built. Returns the absolute path.
    """
    path = os.path.abspath(path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.wm.save_as_mainfile(filepath=path, relative_remap=True, compress=compress)
    bpy.ops.file.make_paths_relative()
    bpy.ops.wm.save_mainfile(compress=compress)
    return path


def contact_sheet(paths, out_path, columns=3, gap_px=6, background=(0.1, 0.1, 0.1)):
    """Tile rendered PNGs (all the same size) into one image for quick review. Returns ``out_path``."""
    import numpy as np

    tiles = []
    for p in paths:
        img = bpy.data.images.load(p, check_existing=False)
        w, h = img.size
        px = np.empty(w * h * 4, dtype=np.float32)
        img.pixels.foreach_get(px)
        bpy.data.images.remove(img)
        tiles.append(px.reshape(h, w, 4))
    h, w = tiles[0].shape[:2]
    rows = int(math.ceil(len(tiles) / float(columns)))
    sheet = np.empty((rows * h + (rows + 1) * gap_px, columns * w + (columns + 1) * gap_px, 4), dtype=np.float32)
    sheet[..., :3] = background
    sheet[..., 3] = 1.0
    for i, tile in enumerate(tiles):
        r, c = divmod(i, columns)
        y = (rows - 1 - r) * (h + gap_px) + gap_px  # pixel rows run bottom-up
        x = c * (w + gap_px) + gap_px
        sheet[y:y + h, x:x + w] = tile[:h, :w]
    out = bpy.data.images.new("hs_contact_sheet", sheet.shape[1], sheet.shape[0], alpha=False)
    out.pixels.foreach_set(sheet.ravel())
    out.filepath_raw = os.path.abspath(out_path)
    out.file_format = "PNG"
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    out.save()
    bpy.data.images.remove(out)
    return os.path.abspath(out_path)


# ------------------------------------------------------------------------------------------- look-dev stage

LOOKDEV_VIEWS = {
    # name: (direction from the subject towards the camera, focal length mm, fraction of the subject framed)
    # The three-quarter view looks from the same side as the hero camera S1 (front-left), so with the
    # project sun (azimuth -60) the light comes from camera-right and rakes across the subject.
    "three_quarter": ((-0.72, -1.0, 0.42), 50.0, 1.0),
    "front": ((0.0, -1.0, 0.12), 50.0, 1.0),
    "detail": ((-0.3, -1.0, 0.28), 85.0, 0.38),
}


def lookdev_stage(objects=None, out_dir=None, name="lookdev", hdri="late_afternoon_clear",
                  sun_azimuth_deg=SUN_AZIMUTH_DEG, ground="neutral", quality="preview", resolution=(960, 720),
                  views=("three_quarter", "front", "detail"), turntable=0, post=True, scene=None,
                  render_views=True, keep_stage=True, hdri_res="2k", exposure=None,
                  sun_elevation_deg=SUN_ELEVATION_DEG):
    """Preview one or more objects under standard light from three standard cameras.

    Any module can call this to look at what it built: a neutral matte ground under the subject, the
    project HDRI with its sun pulled into a lamp standing where the art bible puts the sun (azimuth
    -60, elevation 28: on the house front, from the right of the hero camera), AgX colour, and one
    small render per view. Build the subject the way it stands in the scene (front towards -Y) and the
    preview shows it in the hero frame's light.

    Args:
        objects: objects to frame; ``None`` frames every mesh in the scene.
        out_dir: where the PNGs go, named ``<name>_<view>.png`` (and ``<name>_sheet.png``).
        hdri: asset role/id of the environment; if it cannot be found a physical sky is used instead.
        sun_azimuth_deg, sun_elevation_deg: where the sun lamp stands (``sun_elevation_deg=None`` keeps
            the height the HDRI's sun was photographed at).
        ground: ``"neutral"`` (18 % grey matte plane just under the subject), a Material, or ``None``.
        quality, resolution: passed to :func:`setup_cycles` (keep previews small: 960x720 at "preview"
            takes on the order of a minute per view on 2 threads).
        views: any of ``"three_quarter"``, ``"front"``, ``"detail"`` (see :data:`LOOKDEV_VIEWS`).
        turntable: additionally render this many views on a circle around the subject (``<name>_turn<i>.png``).
        post: apply the default :func:`setup_post` finishing.
        render_views: False only builds the stage and cameras (returns no images).
        keep_stage: False removes the ground, cameras, lamp and world again after rendering.
        hdri_res: HDRI resolution for the stage (2k lights the same and loads faster).
        exposure: stops; ``None`` uses the scene grade, i.e. the light's metered ``exposure_ev`` plus
            :data:`EXPOSURE_BIAS_EV`, so a preview is as bright as the same material in the scene. The
            white balance is :data:`WHITE_BALANCE_K` either way.

    Returns a dict: ``images`` ({view: path}), ``sheet`` (contact sheet path or None), ``cameras``
    ({view: object}), ``stats`` ({view: render() result}), ``sun`` (world dict of setup_world_*).
    """
    scene = _scene(scene)
    if objects is None:
        objects = [o for o in scene.objects if o.type == "MESH"]
    objects = [objects] if isinstance(objects, bpy.types.Object) else list(objects)
    lo, hi = world_bounds(objects)
    centre = (lo + hi) * 0.5
    radius = max((hi - lo).length * 0.5, 0.05)
    stage = get_collection(STAGE_COLLECTION, scene=scene)

    setup_cycles(scene, quality, resolution=resolution, persistent_data=True)
    try:
        light = setup_world_hdri(scene, hdri, sun_azimuth_deg=sun_azimuth_deg, sun_lamp=True, res=hdri_res,
                                 sun_elevation_deg=sun_elevation_deg)
        if light["sun"] is not None:
            link_object(light["sun"], stage, scene)
    except (KeyError, FileNotFoundError):
        light = setup_world_sky(scene, sun_azimuth_deg=sun_azimuth_deg,
                                sun_elevation_deg=SUN_ELEVATION_DEG if sun_elevation_deg is None else sun_elevation_deg)
    setup_color(scene, exposure=light["exposure_ev"] + EXPOSURE_BIAS_EV if exposure is None else exposure,
                white_balance_k=WHITE_BALANCE_K)

    if ground is not None:
        size = max(60.0, radius * 40.0)
        plane = make_ground("hs_stage_ground", (size, size), cell_m=size / 8.0, collection=stage)
        plane.location = (centre.x, centre.y, lo.z - 0.001)
        plane.data.materials.append(ground if isinstance(ground, bpy.types.Material)
                                    else simple_material("hs_stage_grey", (0.18, 0.18, 0.18), roughness=0.9))
    if post:
        setup_post(scene)
    else:
        clear_post(scene)

    aspect = resolution[0] / float(resolution[1])
    cameras = {}

    corners = [Vector((x, y, z)) for x in (lo.x, hi.x) for y in (lo.y, hi.y) for z in (lo.z, hi.z)]

    def place(view_name, direction, focal, fraction):
        d = Vector(direction).normalized()
        tan_h = 18.0 / focal  # horizontal half angle of a 36 mm sensor
        tan_v = tan_h / aspect
        target = centre if fraction >= 1.0 else centre + Vector((0.0, 0.0, (hi.z - lo.z) * 0.12))
        # camera basis for this direction, then the smallest distance that keeps every bound corner in frame
        right = Vector((0.0, 0.0, 1.0)).cross(d)
        right = right.normalized() if right.length > 1e-6 else Vector((1.0, 0.0, 0.0))
        up = d.cross(right)
        distance = 0.0
        for c in corners:
            rel = (c - target) * fraction
            distance = max(distance, abs(rel.dot(right)) / tan_h + rel.dot(d), abs(rel.dot(up)) / tan_v + rel.dot(d))
        distance = max(distance * 1.12, radius * 0.2)
        cam = add_camera(scene, target + d * distance, target, focal_mm=focal, name="hs_cam_" + view_name,
                         make_active=False, collection=stage)
        if cam.location.z < lo.z + 0.15:
            cam.location.z = lo.z + 0.15
            look_at(cam, target)
        cameras[view_name] = cam

    for v in views:
        place(v, *LOOKDEV_VIEWS[v])
    for i in range(int(turntable)):
        a = math.tau * i / turntable
        place("turn%02d" % i, (math.sin(a), -math.cos(a), 0.35), 50.0, 1.0)

    images, stats, sheet = {}, {}, None
    if render_views:
        if out_dir is None:
            raise ValueError("lookdev_stage: give out_dir (or render_views=False)")
        for view_name, cam in cameras.items():
            path = os.path.join(out_dir, "%s_%s.png" % (name, view_name))
            stats[view_name] = render(scene, path, camera=cam)
            images[view_name] = path
        if len(images) > 1:
            sheet = contact_sheet(list(images.values()), os.path.join(out_dir, "%s_sheet.png" % name),
                                  columns=min(3, len(images)))
    scene.render.use_persistent_data = False
    if not keep_stage:
        for o in list(stage.objects):
            bpy.data.objects.remove(o, do_unlink=True)
        bpy.data.collections.remove(stage)
        clear_post(scene)
        cameras = {}
    return {"images": images, "sheet": sheet, "cameras": cameras, "stats": stats, "sun": light}
