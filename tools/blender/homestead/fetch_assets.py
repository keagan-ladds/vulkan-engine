#!/usr/bin/env python3
"""Download the Poly Haven (CC0) assets the homestead look-dev scene uses.

The manifest ``assets.json`` (next to this file) names every scanned material set, HDRI and glTF model the
scene needs, why it was chosen, and the exact files (URL, size, md5) at the default resolution. This script
fills the cache directory with them::

    tools/blender/homestead/.cache/polyhaven/
        textures/<id>/<id>_<map>_2k.<ext>      diffuse/roughness/AO/ARM as jpg, normal_gl/displacement as exr
        hdris/<id>/<id>_4k.exr
        models/<id>/<id>_2k.gltf, <id>.bin, textures/*_2k.jpg

Usage (standard library only, safe to re-run; files already present with the right size are skipped)::

    python3 fetch_assets.py                    # everything pinned in assets.json
    python3 fetch_assets.py --4k clay_plaster,rough_wood   # additionally fetch these ids at 4k
    python3 fetch_assets.py --4k all --only textures       # every texture at 4k as well
    python3 fetch_assets.py --alternates       # also fetch the runners-up listed under "alternates"
    python3 fetch_assets.py --ids Barrel_01    # restrict to some ids
    python3 fetch_assets.py --verify           # re-hash every pinned file against its md5
    python3 fetch_assets.py --resolve          # (re)pin files for entries edited by hand, rewrite assets.json
    python3 fetch_assets.py --list             # print role -> id and what is on disk

4k files sit beside the 2k ones and follow the same naming with ``_4k`` in place of ``_2k``; use
:func:`local_maps` / :func:`local_file` to get the best resolution present on disk.

Adding an asset: add ``{"id": "<poly haven id>", "why": "..."}`` under the right role in assets.json and run
``--resolve`` (queries api.polyhaven.com and pins the file list, tile size, displacement scale and so on).

Downloads are untrusted data: they are only ever written below the cache directory, nothing is executed,
and only https URLs on the Poly Haven hosts are accepted.
"""

import argparse
import hashlib
import json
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
)
HDRI_FORMATS = ("exr", "hdr")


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


# -------------------------------------------------------------------------------------------- manifest


def load_manifest(path=DEFAULT_MANIFEST):
    """Parse assets.json."""
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


def save_manifest(manifest, path=DEFAULT_MANIFEST):
    """Write assets.json (stable key order as given, 2-space indent)."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2, ensure_ascii=False)
        f.write("\n")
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
    """``{map name: absolute path}`` for a texture entry, preferring 4k files when they were fetched."""
    return {name: local_file(rel, cache_root, prefer) for name, rel in entry.get("maps", {}).items()}


# --------------------------------------------------------------------------------------------- resolve


def _file_record(rel_path, api_file):
    _check_url(api_file["url"])
    rel_path = rel_path.replace("\\", "/")
    parts = rel_path.split("/")
    if rel_path.startswith("/") or ".." in parts or "" in parts:
        raise ValueError("unsafe path %r" % rel_path)
    return {"path": rel_path, "url": api_file["url"], "size": api_file["size"], "md5": api_file.get("md5")}


def _pick_res(by_res, res, what):
    if res not in by_res:
        have = sorted(by_res, key=lambda r: int(r[:-1]))
        raise KeyError("%s is not offered at %s (has %s)" % (what, res, ", ".join(have)))
    return by_res[res]


def resolve_texture(asset_id, res, cache_root, refresh=False):
    """Query the API for a texture set; return ``{"maps": {...}, "files": [...]}`` at ``res``."""
    api = api_json("files", asset_id, cache_root, refresh)
    maps, files = {}, []
    for name, key, formats in TEXTURE_MAPS:
        if key not in api or res not in api[key]:
            continue
        fmt = next((f for f in formats if f in api[key][res]), None)
        if fmt is None:
            continue
        f = api[key][res][fmt]
        rel = "textures/%s/%s" % (asset_id, os.path.basename(f["url"]))
        maps[name] = rel
        files.append(_file_record(rel, f))
    if "diffuse" not in maps:
        raise KeyError("%s has no diffuse map at %s" % (asset_id, res))
    return {"maps": maps, "files": files}


def texture_displacement_scale(asset_id, res, cache_root, refresh=False):
    """Displacement scale in metres as authored by Poly Haven (read from the set's MaterialX file)."""
    api = api_json("files", asset_id, cache_root, refresh)
    try:
        url = api["mtlx"][res]["mtlx"]["url"]
    except KeyError:
        return None
    path = os.path.join(cache_root, "_api", "%s.%s.mtlx" % (asset_id, res))
    if refresh or not os.path.isfile(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(http_get(url))
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        text = f.read()
    m = re.search(r"<displacement\b.*?</displacement>", text, re.S)
    if not m:
        return None
    s = re.search(r'name="scale"[^>]*value="([0-9.eE+\-]+)"', m.group(0))
    return float(s.group(1)) if s else None


def resolve_hdri(asset_id, res, cache_root, refresh=False):
    """Return ``{"file": rel, "files": [...]}`` for an HDRI at ``res`` (exr preferred, else hdr)."""
    api = api_json("files", asset_id, cache_root, refresh)
    by_fmt = _pick_res(api["hdri"], res, asset_id)
    fmt = next(f for f in HDRI_FORMATS if f in by_fmt)
    f = by_fmt[fmt]
    rel = "hdris/%s/%s" % (asset_id, os.path.basename(f["url"]))
    return {"file": rel, "files": [_file_record(rel, f)]}


def resolve_model(asset_id, res, cache_root, variants=(), refresh=False):
    """Return ``{"gltf": rel, "files": [...], "variants": {...}}`` for a glTF model at ``res``.

    ``variants`` names extra texture sets Poly Haven ships for the model but the .gltf does not
    reference (for example ``oxide_grey`` for Barrel_01, ``dry`` for the grass sets).
    """
    api = api_json("files", asset_id, cache_root, refresh)
    g = _pick_res(api["gltf"], res, asset_id)["gltf"]
    root = "models/%s/" % asset_id
    gltf_rel = root + os.path.basename(g["url"])
    files = [_file_record(gltf_rel, g)]
    for rel, inc in sorted(g.get("include", {}).items()):
        files.append(_file_record(root + rel, inc))
    out = {"gltf": gltf_rel, "files": files}
    var_out = {}
    for variant in variants:
        maps = {}
        for name, suffix in VARIANT_MAPS:
            key = "%s_%s" % (variant, suffix)
            if key in api and res in api[key] and "jpg" in api[key][res]:
                f = api[key][res]["jpg"]
                rel = root + "textures/" + os.path.basename(f["url"])
                maps[name] = rel
                if not any(x["path"] == rel for x in files):
                    files.append(_file_record(rel, f))
        if not maps:
            raise KeyError("%s has no texture variant %r" % (asset_id, variant))
        var_out[variant] = maps
    if var_out:
        out["variants"] = var_out
    return out


def gltf_triangles(gltf_path):
    """Count triangles in a .gltf: ``(unique mesh data, total over node instances)``."""
    with open(gltf_path, "r", encoding="utf-8") as f:
        g = json.load(f)
    acc = g.get("accessors", [])
    per_mesh = []
    for mesh in g.get("meshes", []):
        n = 0
        for prim in mesh.get("primitives", []):
            if prim.get("mode", 4) != 4:
                continue
            if "indices" in prim:
                n += acc[prim["indices"]]["count"] // 3
            else:
                n += acc[prim["attributes"]["POSITION"]]["count"] // 3
        per_mesh.append(n)
    instanced = sum(per_mesh[node["mesh"]] for node in g.get("nodes", []) if "mesh" in node)
    return sum(per_mesh), instanced


def resolve_entry(kind, entry, res, cache_root, refresh=False):
    """Resolve one manifest entry at ``res`` without touching it; returns the resolved dict."""
    aid = entry["id"]
    if kind == "textures":
        return resolve_texture(aid, res, cache_root, refresh)
    if kind == "hdris":
        return resolve_hdri(aid, res, cache_root, refresh)
    if kind == "models":
        variants = entry.get("variant_names") or sorted(entry.get("variants", {}))
        return resolve_model(aid, res, cache_root, variants, refresh)
    raise KeyError(kind)


def pin_entry(kind, entry, cache_root, refresh=False):
    """Fill an entry in place from the API: file list plus catalogue facts (sizes in metres)."""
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
        scale = texture_displacement_scale(aid, res, cache_root, refresh)
        if scale is not None:
            entry["displacement_scale_m"] = scale
        entry["maps"] = resolved["maps"]
    elif kind == "hdris":
        entry["file"] = resolved["file"]
    else:
        if dims:
            entry["catalogue_dimensions_m"] = [round(d / 1000.0, 3) for d in dims[:3]]
        entry["gltf"] = resolved["gltf"]
        if "variants" in resolved:
            entry["variants"] = resolved["variants"]
        local = os.path.join(cache_root, resolved["gltf"])
        if os.path.isfile(local):
            unique, instanced = gltf_triangles(local)
            entry["triangles"] = instanced
            if unique != instanced:
                entry["triangles_unique_mesh_data"] = unique
    entry["files"] = resolved["files"]
    return entry


# -------------------------------------------------------------------------------------------- download


def _md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def fetch_file(record, cache_root, verify=False):
    """Download one pinned file unless it is already there. Returns ``(status, path, bytes)``.

    A file counts as present when it exists with the pinned size (and, with ``verify``, the pinned md5).
    Data goes to ``<name>.part`` first and is renamed only after size and md5 check out.
    """
    dst = os.path.join(cache_root, record["path"])
    if not os.path.abspath(dst).startswith(os.path.abspath(cache_root) + os.sep):
        raise ValueError("path escapes the cache: %r" % record["path"])
    size, md5 = record.get("size"), record.get("md5")
    if os.path.isfile(dst) and (size is None or os.path.getsize(dst) == size):
        if not verify or md5 is None or _md5(dst) == md5:
            return "ok", dst, 0
    data = http_get(record["url"])
    if size is not None and len(data) != size:
        raise RuntimeError("%s: got %d bytes, expected %d" % (record["path"], len(data), size))
    if md5 is not None and hashlib.md5(data).hexdigest() != md5:
        raise RuntimeError("%s: md5 mismatch" % record["path"])
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + ".part"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, dst)
    return "fetched", dst, len(data)


def fetch_all(records, cache_root, jobs=6, verify=False):
    """Fetch many file records in parallel; returns ``(n_fetched, n_present, bytes, errors)``."""
    seen, unique = set(), []
    for r in records:
        if r["path"] not in seen:
            seen.add(r["path"])
            unique.append(r)
    fetched = present = nbytes = 0
    errors = []

    def one(rec):
        try:
            return fetch_file(rec, cache_root, verify)
        except Exception as e:  # report at the end, keep going with the rest
            return "error", rec["path"], e

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for status, path, extra in pool.map(one, unique):
            if status == "error":
                errors.append((path, extra))
                print("  FAILED %s: %s" % (path, extra), file=sys.stderr)
            elif status == "fetched":
                fetched += 1
                nbytes += extra
                print("  fetched %s (%.1f MB)" % (os.path.relpath(path, cache_root), extra / 1e6))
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
    ap.add_argument("--ids", default=None, help="comma list of asset ids to restrict to")
    ap.add_argument("--4k", dest="hires", default=None, metavar="IDS",
                    help="comma list of texture/model ids to ALSO fetch at 4k, or 'all'")
    ap.add_argument("--alternates", action="store_true", help="also fetch the runners-up listed under 'alternates'")
    ap.add_argument("--verify", action="store_true", help="re-hash files already on disk against the pinned md5")
    ap.add_argument("--resolve", action="store_true",
                    help="query the API and (re)pin files/sizes for entries that lack them, then rewrite the manifest")
    ap.add_argument("--refresh", action="store_true", help="with --resolve/--4k/--alternates: ignore cached API replies")
    ap.add_argument("--list", action="store_true", help="print role -> id and whether its files are on disk; fetch nothing")
    ap.add_argument("--jobs", type=int, default=6, help="parallel downloads (default 6)")
    args = ap.parse_args(argv)

    kinds = tuple(k for k in KINDS if args.only is None or k in _id_set(args.only))
    only_ids = _id_set(args.ids)
    hires = _id_set(args.hires)
    manifest = load_manifest(args.manifest)
    cache_root = os.path.abspath(args.cache)
    os.makedirs(cache_root, exist_ok=True)

    def wanted(entry):
        return only_ids is None or entry["id"] in only_ids

    if args.resolve:
        n = 0
        for kind, role, entry, _alt in iter_entries(manifest, kinds):
            if wanted(entry) and (args.refresh or "files" not in entry or only_ids is not None):
                pin_entry(kind, entry, cache_root, args.refresh)
                n += 1
                print("pinned %s %s -> %s (%d files)" % (kind, role, entry["id"], len(entry["files"])))
        save_manifest(manifest, args.manifest)
        print("%d entries pinned, wrote %s" % (n, args.manifest))

    if args.list:
        for kind, role, entry, alt in iter_entries(manifest, kinds, alternates=True):
            files = entry.get("files", [])
            have = sum(os.path.isfile(os.path.join(cache_root, f["path"])) for f in files)
            state = "%d/%d files" % (have, len(files)) if files else "not pinned (fetched on demand)"
            print("%-8s %-34s %-36s %s" % (kind, role, entry["id"], state))
        return 0

    records = []
    for kind, role, entry, alt in iter_entries(manifest, kinds, alternates=args.alternates):
        if not wanted(entry):
            continue
        if "files" in entry:
            records.extend(entry["files"])
        else:  # alternates (and hand-added entries not yet pinned) are resolved on the fly
            res = entry.get("resolution", DEFAULT_RES[kind])
            records.extend(resolve_entry(kind, entry, res, cache_root, args.refresh)["files"])
        if hires and kind != "hdris" and ("all" in hires or entry["id"] in hires):
            try:
                records.extend(resolve_entry(kind, entry, HIGH_RES, cache_root, args.refresh)["files"])
            except KeyError as e:
                print("  no %s for %s: %s" % (HIGH_RES, entry["id"], e), file=sys.stderr)

    print("%d files wanted, cache %s" % (len({r["path"] for r in records}), cache_root))
    fetched, present, nbytes, errors = fetch_all(records, cache_root, args.jobs, args.verify)
    print("fetched %d files (%.1f MB), %d already present, %d failed; cache is %.2f GB" % (
        fetched, nbytes / 1e6, present, len(errors), dir_size(cache_root) / 1e9))
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
