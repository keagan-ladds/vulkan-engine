#!/usr/bin/env python3
"""Download the Poly Haven (CC0) assets the homestead look-dev scene uses.

``assets.json`` (next to this file) names every scanned material set, HDRI and glTF model the scene needs,
by role, with why it was chosen and what was measured from it. ``assets.lock.json`` pins the exact files
behind those entries (URL, size, md5). This script fills the cache directory with them::

    tools/blender/homestead/.cache/polyhaven/
        textures/<id>/<id>_<map>_2k.<ext>      diffuse/roughness/AO/ARM as jpg, normal_gl/displacement as exr
        hdris/<id>/<id>_4k.exr
        models/<id>/<id>_2k.gltf, <id>.bin, textures/*_2k.jpg

Usage (standard library only; safe to re-run, files already present with the right size are skipped)::

    python3 fetch_assets.py                    # every role in assets.json (+ 4k for the ids in "fetch_4k")
    python3 fetch_assets.py --alternates       # also the runners-up listed under "alternates"
    python3 fetch_assets.py --4k clay_plaster,rough_wood   # additionally fetch these ids at 4k
    python3 fetch_assets.py --4k all --only textures       # every texture at 4k as well
    python3 fetch_assets.py --ids Barrel_01    # restrict to some ids (alternates included)
    python3 fetch_assets.py --verify           # re-hash every pinned file against its md5
    python3 fetch_assets.py --resolve          # pin entries added/edited by hand, rewrite manifest and lock
    python3 fetch_assets.py --list             # print role -> id and what is on disk

4k files sit beside the 2k ones under the same name with ``_4k`` in place of ``_2k``; scene scripts call
:func:`local_maps` / :func:`local_file` to get the best resolution present on disk.

Adding an asset: add ``{"id": "<poly haven id>", "why": "..."}`` under the right role in assets.json and run
``--resolve`` (asks api.polyhaven.com for the file list, tile size and so on), then
``verify_assets.py --write`` to open and measure it (displacement scale, sun position, model size).

Downloads are untrusted data: they are only ever written below the cache directory, nothing is executed,
and only https URLs on the two Poly Haven hosts are accepted.
"""

import argparse
import hashlib
import json
import math
import os
import re
import sys
import time
import urllib.error
import urllib.request
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_MANIFEST = os.path.join(HERE, "assets.json")
DEFAULT_CACHE = os.path.join(HERE, ".cache", "polyhaven")

API_URL = "https://api.polyhaven.com"
ALLOWED_HOSTS = ("api.polyhaven.com", "dl.polyhaven.org")
USER_AGENT = "asset-fetcher/1.0"  # generic on purpose: say nothing about the project
KINDS = ("textures", "hdris", "models")
DEFAULT_RES = {"textures": "2k", "hdris": "4k", "models": "2k"}
HIGH_RES = "4k"
RETRIES = 4
TIMEOUT_S = 120
ONE_LINE_MAX = 150  # manifest layout: longest dict/list kept on a single line

# Texture maps we want: (manifest key, Poly Haven file key, formats in order of preference).
# Colour-like 8-bit maps come as jpg; normals and height come as exr (float, no banding, linear by
# definition), falling back to png then jpg when a set does not offer exr.
TEXTURE_MAPS = (
    ("diffuse", "Diffuse", ("jpg",)),
    ("normal_gl", "nor_gl", ("exr", "png", "jpg")),
    ("roughness", "Rough", ("jpg",)),
    ("displacement", "Displacement", ("exr", "png", "jpg")),
    ("ao", "AO", ("jpg",)),
    ("arm", "arm", ("jpg",)),  # packed: R = AO, G = roughness, B = metalness
    ("metalness", "Metal", ("jpg",)),
    ("mask", "Mask", ("jpg", "png")),  # opacity, only a few sets (open-weave cloth) have it
)
# Model texture-variant maps (e.g. Barrel_01 "oxide_grey"): manifest key -> file key suffix.
VARIANT_MAPS = (
    ("diffuse", "diff"),
    ("normal_gl", "nor_gl"),
    ("roughness", "roughness"),
    ("metalness", "metallic"),
    ("arm", "arm"),
    ("opacity", "opacity"),
)
HDRI_FORMATS = ("exr", "hdr")
# Maps Poly Haven ships for a model but leaves out of its glTF package ("Alpha", "leaves_alpha",
# "speakers_opacity", "translucency", ...). They matter: the package's base colour textures are jpg, with
# no alpha channel, so every cut-out material (leaf and twig cards, bristles, glass) needs its alpha map
# wired in by hand - verify_assets.import_model() does that.
MODEL_EXTRA_MAP_RE = re.compile(r"^(?:.+_)?(?:alpha|opacity|translucency)$", re.IGNORECASE)
MODEL_EXTRA_MAP_FORMATS = ("png", "jpg")  # png first: lossless edges on cut-outs


# --------------------------------------------------------------------------------------------- network


def _check_url(url):
    """Refuse anything that is not https on a Poly Haven host."""
    m = re.match(r"^https://([^/:]+)/", url)
    if not m or m.group(1) not in ALLOWED_HOSTS:
        raise ValueError("refusing URL outside Poly Haven: %r" % url)


def http_get(url):
    """Return the body of ``url`` (bytes), retrying transient failures with back-off."""
    _check_url(url)
    last = None
    for attempt in range(RETRIES):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
            with urllib.request.urlopen(req, timeout=TIMEOUT_S) as resp:
                return resp.read()
        except urllib.error.HTTPError as e:
            if e.code in (400, 401, 403, 404):
                raise
            last = e
        except (urllib.error.URLError, OSError) as e:
            last = e
        time.sleep(1.5 * (attempt + 1))
    raise RuntimeError("giving up on %s: %s" % (url, last))


def api_json(endpoint, asset_id, cache_root, refresh=False):
    """Return the parsed JSON of ``/<endpoint>/<asset_id>``, cached under ``<cache>/_api/``."""
    if not re.match(r"^[A-Za-z0-9_\-]+$", asset_id):
        raise ValueError("bad asset id %r" % asset_id)
    path = os.path.join(cache_root, "_api", "%s.%s.json" % (asset_id, endpoint))
    if not refresh and os.path.isfile(path):
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    data = http_get("%s/%s/%s" % (API_URL, endpoint, asset_id))
    parsed = json.loads(data.decode("utf-8"))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return parsed


# ----------------------------------------------------------------------------------- manifest and lock


def load_manifest(path=DEFAULT_MANIFEST):
    """Parse assets.json."""
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def _dumps(obj, level=0):
    """JSON text, 2-space indent, with small all-scalar dicts/lists kept on one line."""
    pad = "  " * level
    if isinstance(obj, (dict, list)) and obj:
        values = list(obj.values()) if isinstance(obj, dict) else obj
        if not any(isinstance(v, (dict, list)) for v in values):
            flat = json.dumps(obj, ensure_ascii=False)
            if len(flat) + len(pad) <= ONE_LINE_MAX:
                return flat
        if isinstance(obj, dict):
            items = ["%s  %s: %s" % (pad, json.dumps(k, ensure_ascii=False), _dumps(v, level + 1))
                     for k, v in obj.items()]
            return "{\n" + ",\n".join(items) + "\n" + pad + "}"
        return "[\n" + ",\n".join("%s  %s" % (pad, _dumps(v, level + 1)) for v in obj) + "\n" + pad + "]"
    return json.dumps(obj, ensure_ascii=False)


def save_manifest(manifest, path=DEFAULT_MANIFEST):
    """Write assets.json (key order as given; see :func:`_dumps` for the layout)."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(_dumps(manifest))
        f.write("\n")
    os.replace(tmp, path)


def lock_path_for(manifest_path=DEFAULT_MANIFEST):
    """``assets.json`` -> ``assets.lock.json`` beside it."""
    return os.path.splitext(manifest_path)[0] + ".lock.json"


def load_lock(path):
    """Parse the lock file: ``{cache-relative path: {"url", "size", "md5"}}`` (empty if it does not exist)."""
    if not os.path.isfile(path):
        return {}
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def save_lock(lock, path):
    """Write the lock file, one file record per line, sorted by path."""
    lines = ["  %s: %s" % (json.dumps(k), json.dumps(lock[k])) for k in sorted(lock)]
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        f.write("{\n" + ",\n".join(lines) + "\n}\n")
    os.replace(tmp, path)


def iter_entries(manifest, kinds=KINDS, alternates=False):
    """Yield ``(kind, role, entry, is_alternate)`` for every asset entry.

    An entry is any dict with an ``"id"``; roles are the dotted path of keys leading to it
    (``"walls.earth_render"``). Alternates are the dicts listed in an entry's ``"alternates"``.
    """

    def walk(kind, node, path):
        if not isinstance(node, dict):
            return
        if "id" in node:
            role = ".".join(path)
            yield kind, role, node, False
            if alternates:
                for alt in node.get("alternates", ()):
                    if isinstance(alt, dict) and "id" in alt:
                        yield kind, role + "~alt", alt, True
            return
        for key, child in node.items():
            if not key.startswith("_"):
                yield from walk(kind, child, path + [key])

    for kind in kinds:
        yield from walk(kind, manifest.get(kind, {}), [])


def find_entry(manifest, role_or_id, alternates=True):
    """Return ``(kind, role, entry)`` for a dotted role (``"walls.earth_render"``) or an asset id."""
    for kind, role, entry, _alt in iter_entries(manifest, alternates=alternates):
        if role_or_id in (role, entry["id"], "%s.%s" % (kind, role)):
            return kind, role, entry
    raise KeyError(role_or_id)


def entry_paths(kind, entry):
    """Cache-relative paths of the files a pinned entry consists of (empty if it is not pinned yet)."""
    if kind == "textures":
        return list(entry.get("maps", {}).values())
    if kind == "hdris":
        return [entry["file"]] if "file" in entry else []
    return list(entry.get("files", []))


def _swap_res(rel_path, res_from, res_to):
    """``..._2k.jpg`` -> ``..._4k.jpg`` (Poly Haven file names end in ``_<res>.<ext>``)."""
    return re.sub(r"_%s(\.[A-Za-z0-9]+)$" % re.escape(res_from), r"_%s\1" % res_to, rel_path)


def local_file(rel_path, cache_root=DEFAULT_CACHE, prefer=(HIGH_RES,)):
    """Absolute path of a manifest file, upgraded to a higher fetched resolution if one is on disk."""
    m = re.search(r"_(\d+k)\.[A-Za-z0-9]+$", rel_path)
    if m:
        for res in prefer:
            cand = os.path.join(cache_root, _swap_res(rel_path, m.group(1), res))
            if os.path.isfile(cand):
                return cand
    return os.path.join(cache_root, rel_path)


def local_maps(entry, cache_root=DEFAULT_CACHE, prefer=(HIGH_RES,)):
    """``{map name: absolute path}`` for a texture entry, preferring 4k files when they were fetched.

    Pass ``prefer=()`` to get exactly the pinned (2k) files.
    """
    return {name: local_file(rel, cache_root, prefer) for name, rel in entry.get("maps", {}).items()}


# ------------------------------------------------------------------------------------ HDRI sun helpers
#
# Blender's Environment Texture node maps an equirectangular image so that (Z up, checked with a
# pole-shadow render in Cycles, Blender 5.x): image centre u = 0.5 faces world +X, u = 0.25 faces +Y,
# u = 0.75 faces -Y, the left/right edge faces -X. A Mapping node (type Point) rotated about Z by
# +r degrees between Texture Coordinate > Generated and the Environment Texture turns the sky by -r.


def hdri_sun_azimuth_deg(sun_u, rotation_z_deg=0.0):
    """World azimuth ``atan2(y, x)`` in degrees of an HDRI sun found at image fraction ``sun_u``.

    ``rotation_z_deg`` is the Z rotation of the Mapping node feeding the Environment Texture.
    """
    return ((0.5 - sun_u) * 360.0 - rotation_z_deg + 180.0) % 360.0 - 180.0


def hdri_rotation_for_azimuth_deg(sun_u, azimuth_deg):
    """Mapping-node Z rotation (degrees) that puts the HDRI sun at world azimuth ``atan2(y, x)``."""
    return ((0.5 - sun_u) * 360.0 - azimuth_deg + 180.0) % 360.0 - 180.0


def hdri_sun_direction(sun_u, elevation_deg, rotation_z_deg=0.0):
    """Unit vector (x, y, z) pointing from the scene towards the HDRI sun."""
    az = math.radians(hdri_sun_azimuth_deg(sun_u, rotation_z_deg))
    el = math.radians(elevation_deg)
    return (math.cos(az) * math.cos(el), math.sin(az) * math.cos(el), math.sin(el))


# --------------------------------------------------------------------------------------------- resolve


def _record(records, rel_path, api_file):
    """Add ``rel_path -> {url, size, md5}`` to ``records`` after checking the path and URL are safe."""
    _check_url(api_file["url"])
    rel_path = rel_path.replace("\\", "/")
    parts = rel_path.split("/")
    if rel_path.startswith("/") or ".." in parts or "" in parts:
        raise ValueError("unsafe path %r" % rel_path)
    records[rel_path] = {"url": api_file["url"], "size": api_file["size"], "md5": api_file.get("md5")}
    return rel_path


def _pick_res(by_res, res, what):
    if res not in by_res:
        have = sorted(by_res, key=lambda r: int(r[:-1]))
        raise KeyError("%s is not offered at %s (has %s)" % (what, res, ", ".join(have)))
    return by_res[res]


def resolve_texture(asset_id, res, cache_root, refresh=False):
    """Ask the API for a texture set; return ``{"maps": {name: path}, "records": {path: file}}`` at ``res``."""
    api = api_json("files", asset_id, cache_root, refresh)
    maps, records = {}, {}
    for name, key, formats in TEXTURE_MAPS:
        if key not in api or res not in api[key]:
            continue
        fmt = next((f for f in formats if f in api[key][res]), None)
        if fmt is None:
            continue
        f = api[key][res][fmt]
        maps[name] = _record(records, "textures/%s/%s" % (asset_id, os.path.basename(f["url"])), f)
    if "diffuse" not in maps:
        raise KeyError("%s has no diffuse map at %s" % (asset_id, res))
    return {"maps": maps, "records": records}


def resolve_hdri(asset_id, res, cache_root, refresh=False):
    """Return ``{"file": path, "records": {...}}`` for an HDRI at ``res`` (exr preferred, else hdr)."""
    api = api_json("files", asset_id, cache_root, refresh)
    by_fmt = _pick_res(api["hdri"], res, asset_id)
    fmt = next(f for f in HDRI_FORMATS if f in by_fmt)
    f = by_fmt[fmt]
    records = {}
    rel = _record(records, "hdris/%s/%s" % (asset_id, os.path.basename(f["url"])), f)
    return {"file": rel, "records": records}


def resolve_model(asset_id, res, cache_root, variants=(), refresh=False):
    """Return ``{"gltf", "files", "variants", "extra_maps", "records"}`` for a glTF model at ``res``.

    ``variants`` names extra texture sets Poly Haven ships for the model but the .gltf does not
    reference (for example ``oxide_grey`` for Barrel_01, ``dry`` for the grass sets). ``extra_maps``
    are the alpha/opacity/translucency maps found for it (see ``MODEL_EXTRA_MAP_RE``).
    """
    api = api_json("files", asset_id, cache_root, refresh)
    g = _pick_res(api["gltf"], res, asset_id)["gltf"]
    root = "models/%s/" % asset_id
    records = {}
    gltf_rel = _record(records, root + os.path.basename(g["url"]), g)
    for rel, inc in sorted(g.get("include", {}).items()):
        _record(records, root + rel, inc)
    out = {"gltf": gltf_rel}
    var_out = {}
    for variant in variants:
        maps = {}
        for name, suffix in VARIANT_MAPS:
            key = "%s_%s" % (variant, suffix)
            if key in api and res in api[key] and "jpg" in api[key][res]:
                f = api[key][res]["jpg"]
                maps[name] = _record(records, root + "textures/" + os.path.basename(f["url"]), f)
        if not maps:
            raise KeyError("%s has no texture variant %r" % (asset_id, variant))
        var_out[variant] = maps
    if var_out:
        out["variants"] = var_out
    extra = {}
    for key in sorted(api):
        if MODEL_EXTRA_MAP_RE.match(key) and isinstance(api[key], dict) and res in api[key]:
            fmt = next((f for f in MODEL_EXTRA_MAP_FORMATS if f in api[key][res]), None)
            if fmt is not None:
                f = api[key][res][fmt]
                extra[key] = _record(records, root + "textures/" + os.path.basename(f["url"]), f)
    if extra:
        out["extra_maps"] = extra
    out["files"] = list(records)
    out["records"] = records
    return out


def resolve_entry(kind, entry, res, cache_root, refresh=False):
    """Resolve one manifest entry at ``res`` without touching it; the result's ``"records"`` are its files."""
    aid = entry["id"]
    if kind == "textures":
        return resolve_texture(aid, res, cache_root, refresh)
    if kind == "hdris":
        return resolve_hdri(aid, res, cache_root, refresh)
    if kind == "models":
        variants = entry.get("variant_names") or sorted(entry.get("variants", {}))
        return resolve_model(aid, res, cache_root, variants, refresh)
    raise KeyError(kind)


def pin_entry(kind, entry, cache_root, lock, refresh=False):
    """Fill an entry in place from the API (paths plus catalogue facts) and add its files to ``lock``."""
    aid = entry["id"]
    res = entry.get("resolution", DEFAULT_RES[kind])
    info = api_json("info", aid, cache_root, refresh)
    entry.setdefault("name", info.get("name"))
    resolved = resolve_entry(kind, entry, res, cache_root, refresh)
    dims = info.get("dimensions") or []
    if kind == "textures":
        if dims:
            entry["tile_size_m"] = [round(d / 1000.0, 3) for d in dims[:2]]
        entry["max_resolution"] = "%dk" % round(max(info.get("max_resolution", [0])) / 1024.0)
        entry["maps"] = resolved["maps"]
    elif kind == "hdris":
        entry["file"] = resolved["file"]
    else:
        entry["gltf"] = resolved["gltf"]
        for key in ("variants", "extra_maps"):
            if key in resolved:
                entry[key] = resolved[key]
        entry["files"] = resolved["files"]
        entry["download_mb"] = round(sum(r["size"] for r in resolved["records"].values()) / 1e6, 1)
    lock.update(resolved["records"])
    return entry


# -------------------------------------------------------------------------------------------- download


def _md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch_file(rel_path, record, cache_root, verify=False):
    """Download one pinned file unless it is already there. Returns ``(status, path, bytes)``.

    A file counts as present when it exists with the pinned size (and, with ``verify``, the pinned md5).
    Data goes to ``<name>.part`` first and is renamed only after size and md5 check out.
    """
    dst = os.path.join(cache_root, rel_path)
    if not os.path.abspath(dst).startswith(os.path.abspath(cache_root) + os.sep):
        raise ValueError("path escapes the cache: %r" % rel_path)
    size, md5 = record.get("size"), record.get("md5")
    if os.path.isfile(dst) and (size is None or os.path.getsize(dst) == size):
        if not verify or md5 is None or _md5(dst) == md5:
            return "ok", dst, 0
    data = http_get(record["url"])
    if size is not None and len(data) != size:
        raise RuntimeError("%s: got %d bytes, expected %d" % (rel_path, len(data), size))
    if md5 is not None and hashlib.md5(data).hexdigest() != md5:
        raise RuntimeError("%s: md5 mismatch" % rel_path)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, dst)
    return "fetched", dst, len(data)


def fetch_all(records, cache_root, jobs=6, verify=False):
    """Fetch ``{path: record}`` in parallel; returns ``(n_fetched, n_present, bytes, errors)``."""
    fetched = present = nbytes = 0
    errors = []

    def one(item):
        try:
            return fetch_file(item[0], item[1], cache_root, verify)
        except Exception as e:  # report at the end, keep going with the rest
            return "error", item[0], e

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for status, path, extra in pool.map(one, sorted(records.items())):
            if status == "error":
                errors.append((path, extra))
                print("  FAILED %s: %s" % (path, extra), file=sys.stderr)
            elif status == "fetched":
                fetched += 1
                nbytes += extra
                print("  fetched %s (%.1f MB)" % (os.path.relpath(path, cache_root), extra / 1e6), flush=True)
            else:
                present += 1
    return fetched, present, nbytes, errors


def dir_size(root):
    """Total size in bytes of the files below ``root``."""
    total = 0
    for base, _dirs, names in os.walk(root):
        for n in names:
            total += os.path.getsize(os.path.join(base, n))
    return total


# ------------------------------------------------------------------------------------------------- CLI


def _id_set(text):
    return None if text is None else {s for s in re.split(r"[,\s]+", text) if s}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--manifest", default=DEFAULT_MANIFEST, help="assets.json to read (default: beside this script)")
    ap.add_argument("--cache", default=DEFAULT_CACHE, help="cache directory to fill (default: .cache/polyhaven)")
    ap.add_argument("--only", default=None, help="comma list of kinds to handle: textures,hdris,models")
    ap.add_argument("--ids", default=None, help="comma list of asset ids to restrict to (alternates included)")
    ap.add_argument("--4k", dest="hires", default=None, metavar="IDS",
                    help="comma list of texture/model ids to ALSO fetch at 4k, or 'all' (on top of the manifest's fetch_4k list)")
    ap.add_argument("--alternates", action="store_true", help="also fetch the runners-up listed under 'alternates'")
    ap.add_argument("--verify", action="store_true", help="re-hash files already on disk against the pinned md5")
    ap.add_argument("--resolve", action="store_true",
                    help="ask the API to pin entries that are not pinned yet (all named by --ids, everything with "
                         "--refresh), then rewrite the manifest and the lock file")
    ap.add_argument("--refresh", action="store_true", help="ignore cached API replies")
    ap.add_argument("--list", action="store_true", help="print role -> id and whether its files are on disk; fetch nothing")
    ap.add_argument("--jobs", type=int, default=6, help="parallel downloads (default 6)")
    args = ap.parse_args(argv)

    kinds = tuple(k for k in KINDS if args.only is None or k in _id_set(args.only))
    only_ids = _id_set(args.ids)
    manifest = load_manifest(args.manifest)
    lock_file = lock_path_for(args.manifest)
    lock = load_lock(lock_file)
    lock_before = json.dumps(lock, sort_keys=True)
    hires = set(manifest.get("fetch_4k", ())) | (_id_set(args.hires) or set())
    cache_root = os.path.abspath(args.cache)
    os.makedirs(cache_root, exist_ok=True)

    def wanted(entry):
        return only_ids is None or entry["id"] in only_ids

    def pinned(kind, entry):
        paths = entry_paths(kind, entry)
        return bool(paths) and all(p in lock for p in paths)

    if args.resolve:
        n = 0
        for kind, role, entry, _alt in iter_entries(manifest, kinds, alternates=True):
            if wanted(entry) and (args.refresh or only_ids is not None or not pinned(kind, entry)):
                pin_entry(kind, entry, cache_root, lock, args.refresh)
                n += 1
                print("pinned %s %s -> %s (%d files)" % (kind, role, entry["id"], len(entry_paths(kind, entry))))
        save_manifest(manifest, args.manifest)
        save_lock(lock, lock_file)
        print("%d entries pinned, wrote %s and %s" % (n, args.manifest, lock_file))

    if args.list:
        for kind, role, entry, alt in iter_entries(manifest, kinds, alternates=True):
            paths = entry_paths(kind, entry)
            have = sum(os.path.isfile(os.path.join(cache_root, p)) for p in paths)
            state = "%d/%d files" % (have, len(paths)) if paths else "not pinned (run --resolve)"
            if kind != "hdris" and any(os.path.isfile(os.path.join(cache_root, _swap_res(p, "2k", HIGH_RES)))
                                       for p in paths if "_2k." in p):
                state += " +4k"
            print("%-8s %-36s %-38s %s" % (kind, role, entry["id"], state))
        return 0

    # Alternates are fetched only on request: --alternates for all of them, or by naming their ids.
    records = {}
    for kind, role, entry, alt in iter_entries(manifest, kinds, alternates=True):
        if not wanted(entry) or (alt and not args.alternates and only_ids is None):
            continue
        if pinned(kind, entry):
            paths = entry_paths(kind, entry)
        else:  # hand-added entry not yet pinned: resolve on the fly (use --resolve to record it in the manifest)
            res = entry.get("resolution", DEFAULT_RES[kind])
            resolved = resolve_entry(kind, entry, res, cache_root, args.refresh)["records"]
            lock.update(resolved)
            paths = list(resolved)
        records.update((p, lock[p]) for p in paths)
        if kind != "hdris" and ("all" in hires or entry["id"] in hires):
            try:
                records.update(resolve_entry(kind, entry, HIGH_RES, cache_root, args.refresh)["records"])
            except KeyError as e:
                print("  no %s for %s: %s" % (HIGH_RES, entry["id"], e), file=sys.stderr)

    if only_ids is not None:
        known = {e["id"] for _k, _r, e, _a in iter_entries(manifest, kinds, alternates=True)}
        for missing in sorted(only_ids - known):
            print("  warning: no %s entry with id %r in the manifest" % ("/".join(kinds), missing), file=sys.stderr)
    print("%d files wanted, cache %s" % (len(records), cache_root))
    fetched, present, nbytes, errors = fetch_all(records, cache_root, args.jobs, args.verify)
    if json.dumps(lock, sort_keys=True) != lock_before and not args.resolve:
        save_lock(lock, lock_file)
    print("fetched %d files (%.1f MB), %d already present%s, %d failed; cache is %.2f GB" % (
        fetched, nbytes / 1e6, present, " and md5-verified" if args.verify else "", len(errors),
        dir_size(cache_root) / 1e9))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
