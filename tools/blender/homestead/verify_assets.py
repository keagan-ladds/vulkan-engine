#!/usr/bin/env python3
"""Open every cached Poly Haven file and measure what the look-dev scripts need to know about it.

Run it after ``fetch_assets.py`` (from any directory except the cache itself; ``python3 -I`` is fine)::

    python3 verify_assets.py                   # open every file that is on disk; exit 1 if any fails
    python3 verify_assets.py --write           # ... and store the measurements in assets.json
    python3 verify_assets.py --only models --thumbs /some/dir    # also render a thumbnail per model
    python3 verify_assets.py --ids clay_plaster,barrel_03

What "opens" means: jpg/png are fully decoded with Pillow; exr/hdr are loaded through ``bpy`` and their
pixels read; each .gltf is imported into an empty Blender scene, once per texture variant. What is
measured (``--write``):

    textures  resolution_px, diffuse_mean_srgb, roughness_mean, displacement {min, max, mean},
              displacement_scale_m / displacement_fit / relief_mm (see fit_displacement_scale)
    hdris     resolution_px, sun {u, v, elevation_deg, azimuth_deg_unrotated, direction_unrotated,
              colour_rgb, sky_colour_rgb, peak_radiance, share_of_sky_light}
    models    triangles, dimensions_m, bbox_min_m, bbox_max_m, objects, materials, cutout_materials,
              texture_px

Scene scripts should bring models in with :func:`import_model` (or call :func:`repair_imported_model`
on what the bare glTF importer made): that wires in the separate alpha maps and applies texture variants.

Needs Pillow, numpy and bpy (the pip ``bpy`` module or Blender's own Python). Cycles thumbnails use
``RENDER_THREADS`` CPU threads. Nothing from the cache is executed: files are only parsed as data.
"""

import argparse
import math
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:  # keeps "python3 -I verify_assets.py" working (-I drops the script directory)
    sys.path.insert(0, HERE)
import fetch_assets as fa  # noqa: E402

RENDER_THREADS = 2  # the machine is shared: never more
THUMB_PX = 384
THUMB_SAMPLES = 32
THUMB_VIEW_DIR = (0.7, -1.0, 0.5)  # camera sits in this direction from the model (front is -Y)
SUN_CORE_DEG = 1.5  # the sun's position is the light-weighted centroid within this angle of the peak
SUN_GLOW_DEG = 5.0  # "share_of_sky_light" counts light within this angle of the sun
SUN_SEARCH_MAX_W = 2048  # HDRIs are box-filtered down to this width before the sun search
LUMA = (0.2126, 0.7152, 0.0722)
DISP_FIT_DOWNSAMPLE = 2  # height and normal maps are box-filtered by this before the scale fit
DISP_FIT_TRUSTED = 0.5  # correlation above which the fitted scale is called reliable


# ------------------------------------------------------------------------------------------ 8-bit maps


def check_image_8bit(path):
    """Fully decode a jpg/png with Pillow; return ``(width, height, mean RGB 0..255)``."""
    from PIL import Image, ImageStat

    with Image.open(path) as im:
        im.load()
        mean = ImageStat.Stat(im.convert("RGB")).mean
        return im.size[0], im.size[1], [round(c, 1) for c in mean]


# --------------------------------------------------------------------------------------- float images


def load_float_image(path):
    """Load an exr/hdr through bpy; return a float32 array (height, width, channels), top row first."""
    import bpy
    import numpy as np

    img = bpy.data.images.load(path, check_existing=False)
    try:
        w, h = img.size
        if w == 0 or h == 0:
            raise IOError("Blender could not read %s" % path)
        px = np.empty(w * h * img.channels, np.float32)
        img.pixels.foreach_get(px)
    finally:
        bpy.data.images.remove(img)
    if not np.isfinite(px).all():
        raise IOError("%s contains NaN/Inf pixels" % path)
    return px.reshape(h, w, -1)[::-1]


def find_sun(img):
    """Locate the sun in an equirectangular float image (height, width, >=3), top row first.

    Returns the dict stored as an HDRI's ``"sun"``. ``u`` runs left to right and ``v`` top to bottom,
    both 0..1. Directions use Blender's Environment Texture convention with no rotation (see
    ``fetch_assets.hdri_sun_direction``).
    """
    import numpy as np

    rgb = img[..., :3].astype(np.float64)
    peak = float((rgb @ np.array(LUMA)).max())
    while rgb.shape[1] > SUN_SEARCH_MAX_W:  # 2x2 box filter
        rgb = (rgb[0::2, 0::2] + rgb[1::2, 0::2] + rgb[0::2, 1::2] + rgb[1::2, 1::2]) / 4.0
    h, w = rgb.shape[:2]
    lum = rgb @ np.array(LUMA)
    # 3x3 blur so one hot pixel on a reflection cannot beat the sun's disc
    pad = np.pad(lum, 1, mode="wrap")
    blur = sum(pad[1 + dy:1 + dy + h, 1 + dx:1 + dx + w] for dy in (-1, 0, 1) for dx in (-1, 0, 1))
    y0, x0 = np.unravel_index(int(np.argmax(blur)), blur.shape)
    el = (0.5 - (np.arange(h) + 0.5) / h) * math.pi  # elevation of each row
    az = (0.5 - (np.arange(w) + 0.5) / w) * 2.0 * math.pi  # Blender azimuth atan2(y, x) of each column
    cos_el = np.cos(el)[:, None]
    dirs = np.stack([np.cos(az)[None, :] * cos_el, np.sin(az)[None, :] * cos_el,
                     np.broadcast_to(np.sin(el)[:, None], (h, w))], -1)
    angle = np.degrees(np.arccos(np.clip(dirs @ dirs[y0, x0], -1.0, 1.0)))
    solid = np.broadcast_to(cos_el * (math.pi / h) * (2.0 * math.pi / w), (h, w))
    core = angle < SUN_CORE_DEG
    c = (dirs * (lum * solid * core)[..., None]).sum((0, 1))
    c /= np.linalg.norm(c)
    elevation = math.degrees(math.asin(c[2]))
    azimuth = math.degrees(math.atan2(c[1], c[0]))
    upper = el[:, None] > 0.0
    sun_rgb = (rgb * (solid * core)[..., None]).sum((0, 1))
    sky = (angle > 20.0) & (el[:, None] > math.radians(10.0))
    sky_rgb = (rgb * (solid * sky)[..., None]).sum((0, 1))
    return {
        "u": round((0.5 - azimuth / 360.0) % 1.0, 4),
        "v": round(0.5 - elevation / 180.0, 4),
        "elevation_deg": round(elevation, 1),
        "azimuth_deg_unrotated": round(azimuth, 1),
        "direction_unrotated": [round(float(x), 4) for x in c],
        "colour_rgb": [round(float(x), 3) for x in sun_rgb / sun_rgb.max()],
        "sky_colour_rgb": [round(float(x), 3) for x in sky_rgb / sky_rgb.max()],
        "peak_radiance": round(peak, 1),
        "share_of_sky_light": round(float((lum * solid * (angle < SUN_GLOW_DEG)).sum() / (lum * solid * upper).sum()), 3),
    }


def fit_displacement_scale(height, normal_gl, tile_size_m):
    """Displacement scale in metres at which a height map agrees with its OpenGL normal map.

    Poly Haven ships height maps normalised to 0..1 without saying how many millimetres that range
    stands for (the 0.01 in its MaterialX files is the same for every set). The normal map does know:
    its slopes are real. This regresses the normal map's slopes on the height map's gradients, in
    metres, so ``scale * height`` reproduces the normals. Returns ``(scale_m, correlation)``; a
    correlation near 1 means the two maps describe the same surface (the 76 mm corrugated iron set
    comes out at its true 18 mm profile depth), a low one (overhangs, heavy detail only in the normal
    map) means the scale is a rough guide to be tuned by eye.

    ``height`` is (h, w), ``normal_gl`` (h, w, 3) in 0..1, both top row first; ``tile_size_m`` is the
    real (width, height) of one repeat.
    """
    import numpy as np

    def box(a, k):
        h, w = a.shape[:2]
        return a[:h - h % k, :w - w % k].reshape(h // k, k, w // k, k, -1).mean((1, 3))

    d = box(height[..., None].astype(np.float64), DISP_FIT_DOWNSAMPLE)[..., 0]
    n = box(normal_gl[..., :3].astype(np.float64), DISP_FIT_DOWNSAMPLE) * 2.0 - 1.0
    if d.shape != n.shape[:2]:
        raise ValueError("height and normal maps differ in size")
    h, w = d.shape
    grad_x = (np.roll(d, -1, 1) - np.roll(d, 1, 1)) / (2.0 * tile_size_m[0] / w)  # per metre, to the right
    grad_y = (np.roll(d, -1, 0) - np.roll(d, 1, 0)) / (2.0 * tile_size_m[1] / h)  # per metre, down the image
    nz = np.maximum(n[..., 2], 0.05)
    slope_x = -n[..., 0] / nz
    slope_y = n[..., 1] / nz  # OpenGL normals: +Y is up the image, rows run down
    num = float((grad_x * slope_x + grad_y * slope_y).sum())
    den = float((grad_x ** 2 + grad_y ** 2).sum())
    tot = float((slope_x ** 2 + slope_y ** 2).sum())
    if den <= 0.0 or tot <= 0.0:
        return 0.0, 0.0
    return num / den, num / math.sqrt(den * tot)


# --------------------------------------------------------------------------------------------- models


def _empty_scene():
    import bpy

    bpy.ops.wm.read_factory_settings(use_empty=True)
    return bpy.context.scene


def _world_bbox(objects):
    from mathutils import Vector

    lo = Vector((math.inf,) * 3)
    hi = Vector((-math.inf,) * 3)
    for o in objects:
        for corner in o.bound_box:
            p = o.matrix_world @ Vector(corner)
            lo = Vector(map(min, lo, p))
            hi = Vector(map(max, hi, p))
    return lo, hi


def _principled(material):
    """The material's Principled BSDF node, or None."""
    if material.node_tree is None:
        return None
    return next((n for n in material.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled"), None)


def _upstream_image_node(socket):
    """First Image Texture node found walking upstream from a node input socket, or None."""
    seen = set()
    stack = [socket]
    while stack:
        for link in stack.pop().links:
            node = link.from_node
            if node.bl_idname == "ShaderNodeTexImage":
                return node
            if node.name not in seen:
                seen.add(node.name)
                stack.extend(i for i in node.inputs if i.is_linked)
    return None


def _load_image(path, non_color):
    import bpy

    image = bpy.data.images.load(path, check_existing=True)
    if non_color:
        image.colorspace_settings.name = "Non-Color"
    return image


def _texture_family(path):
    """``.../shrub_02_leaves_diff_2k.jpg`` -> ``shrub_02_leaves``: maps of one texture set share this stem."""
    name = os.path.basename(path).lower()
    m = re.match(r"^(.*)_(?:diff|alpha|opacity|translucency)_\d+k\.[a-z0-9]+$", name)
    return m.group(1) if m else None


def import_model(entry, cache_root=fa.DEFAULT_CACHE, variant=None):
    """Import a manifest model into the current scene, repaired and ready to render; returns its objects.

    This is Blender's glTF importer followed by :func:`repair_imported_model` (read that for why a bare
    import is not enough). The best resolution on disk is used (4k if it was fetched). Objects keep the
    importer's orientation: Z up, metres, origin as authored (at the base for almost every model).
    """
    import bpy

    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=fa.local_file(entry["gltf"], cache_root))
    objects = [o for o in bpy.data.objects if o not in before]
    repair_imported_model(objects, entry, cache_root, variant)
    return objects


def repair_imported_model(objects, entry, cache_root=fa.DEFAULT_CACHE, variant=None):
    """Fix the materials of a freshly imported Poly Haven glTF model, in place.

    * The package's base colour textures are jpg, which has no alpha channel, although leaf, twig,
      bristle and glass materials are cut-outs. Their opacity ships as separate files (``extra_maps`` in
      the manifest). Each one is wired into the Alpha input of every material whose base colour image
      belongs to the same texture set; without this, card-based plants render as black blobs.
    * ``variant`` (a key of the entry's ``variants``, e.g. ``"oxide_grey"`` for Barrel_01 or ``"dry"``
      for the grass sets) swaps in a texture set the .gltf does not reference.

    ``objects`` are the objects the glTF importer created for ``entry`` (a manifest model entry).
    """
    if variant is not None and variant not in entry.get("variants", {}):
        raise KeyError("%s has no variant %r (has: %s)" % (entry["id"], variant, ", ".join(entry.get("variants", {}))))
    materials = []
    for o in objects:
        for slot in o.material_slots:
            if slot.material is not None and slot.material not in materials:
                materials.append(slot.material)

    def base_colour_node(material):
        bsdf = _principled(material)
        node = _upstream_image_node(bsdf.inputs["Base Color"]) if bsdf else None
        return node if node is not None and node.image is not None else None

    # Remember which texture set each material was authored with, before a variant replaces it.
    authored_family = {}
    for material in materials:
        base = base_colour_node(material)
        if base is not None:
            authored_family[material.name] = _texture_family(base.image.filepath)

    if variant is not None:
        maps = entry["variants"][variant]
        # glTF packs roughness and metalness into one image (the ARM map), so those two swap together.
        for map_name, socket_name, non_color in (("diffuse", "Base Color", False), ("normal_gl", "Normal", True),
                                                 ("arm", "Roughness", True)):
            if map_name not in maps:
                continue
            image = _load_image(fa.local_file(maps[map_name], cache_root), non_color)
            for material in materials:
                bsdf = _principled(material)
                node = _upstream_image_node(bsdf.inputs[socket_name]) if bsdf else None
                if node is not None:
                    node.image = image

    alpha_maps = {}  # texture family -> (manifest key, path)
    for key, rel in entry.get("extra_maps", {}).items():
        if key.lower().endswith(("alpha", "opacity")):
            path = fa.local_file(rel, cache_root)
            alpha_maps[_texture_family(path)] = (key, path)
    for material in materials:
        base = base_colour_node(material)
        if base is None:
            continue
        # A variant with its own opacity map uses it (the painted lantern); one that only recolours the
        # model (the dry grasses) keeps the cut-out of the texture set it replaced.
        for family in (_texture_family(base.image.filepath), authored_family.get(material.name)):
            if family in alpha_maps:
                break
        else:
            continue
        key, path = alpha_maps[family]
        tree = material.node_tree
        node = tree.nodes.new("ShaderNodeTexImage")
        node.label = "alpha (%s)" % key
        node.image = _load_image(path, True)
        node.location = (base.location.x, base.location.y - 320.0)
        for link in base.inputs["Vector"].links:  # same UV transform as the base colour
            tree.links.new(link.from_socket, node.inputs["Vector"])
        tree.links.new(node.outputs["Color"], _principled(material).inputs["Alpha"])


def measure_model(entry, cache_root=fa.DEFAULT_CACHE, thumb_path=None, variant=None):
    """Import a model into an empty scene; return its measurements, optionally rendering a thumbnail."""
    import bpy

    scene = _empty_scene()
    meshes = [o for o in import_model(entry, cache_root, variant) if o.type == "MESH"]
    bpy.context.view_layer.update()
    if not meshes:
        raise IOError("no mesh objects in %s" % entry["gltf"])
    triangles = 0
    for o in meshes:
        o.data.calc_loop_triangles()
        triangles += len(o.data.loop_triangles)
    lo, hi = _world_bbox(meshes)
    images = [i for i in bpy.data.images if i.type == "IMAGE" and i.source == "FILE"]
    missing = [i.name for i in images if i.size[0] == 0]
    if missing:
        raise IOError("textures failed to load: %s" % ", ".join(missing))
    materials = sorted({s.material for o in meshes for s in o.material_slots if s.material}, key=lambda m: m.name)
    out = {
        "triangles": triangles,
        "dimensions_m": [round(v, 3) for v in (hi - lo)],
        "bbox_min_m": [round(v, 3) for v in lo],
        "bbox_max_m": [round(v, 3) for v in hi],
        "objects": sorted(o.name for o in meshes),
        "materials": [m.name for m in materials],
        "cutout_materials": [m.name for m in materials if _principled(m) and _principled(m).inputs["Alpha"].is_linked],
        "texture_px": max(max(i.size[:]) for i in images) if images else 0,
    }
    if not out["cutout_materials"]:
        del out["cutout_materials"]
    if thumb_path:
        _render_thumbnail(scene, lo, hi, thumb_path)
    return out


def _render_thumbnail(scene, lo, hi, path):
    """Render the imported model on a grey ground under a plain sun and sky (Cycles, CPU)."""
    import bpy
    from mathutils import Vector

    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = THUMB_SAMPLES
    scene.cycles.use_denoising = True
    scene.cycles.max_bounces = 4
    scene.render.threads_mode = "FIXED"
    scene.render.threads = RENDER_THREADS
    scene.render.resolution_x = scene.render.resolution_y = THUMB_PX
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "PNG"
    scene.view_settings.view_transform = "Standard"
    world = bpy.data.worlds.new("thumb_world")
    if world.node_tree is None:  # Blender < 5: node trees are opt-in
        world.use_nodes = True
    background = next(n for n in world.node_tree.nodes if n.bl_idname == "ShaderNodeBackground")
    background.inputs["Color"].default_value = (0.55, 0.65, 0.85, 1.0)
    background.inputs["Strength"].default_value = 0.9
    scene.world = world
    sun = bpy.data.objects.new("thumb_sun", bpy.data.lights.new("thumb_sun", "SUN"))
    sun.data.energy = 4.0
    sun.data.angle = math.radians(2.0)
    sun.rotation_euler = (math.radians(50.0), 0.0, math.radians(-35.0))
    scene.collection.objects.link(sun)
    centre = (lo + hi) / 2.0
    radius = (hi - lo).length / 2.0
    bpy.ops.mesh.primitive_plane_add(size=max(20.0 * radius, 2.0), location=(centre.x, centre.y, lo.z - 1e-4))
    ground = bpy.data.materials.new("thumb_ground")
    if ground.node_tree is None:
        ground.use_nodes = True
    bsdf = next(n for n in ground.node_tree.nodes if n.bl_idname == "ShaderNodeBsdfPrincipled")
    bsdf.inputs["Base Color"].default_value = (0.35, 0.33, 0.31, 1.0)
    bpy.context.active_object.data.materials.append(ground)
    cam = bpy.data.objects.new("thumb_cam", bpy.data.cameras.new("thumb_cam"))
    cam.data.lens = 60.0
    half_fov = math.atan(18.0 / cam.data.lens)  # 36 mm sensor
    distance = radius / math.sin(half_fov) * 1.05
    view = Vector(THUMB_VIEW_DIR).normalized()
    cam.location = centre + view * distance
    cam.rotation_euler = (-view).to_track_quat("-Z", "Y").to_euler()
    cam.data.clip_start = distance * 0.01
    cam.data.clip_end = distance * 10.0
    scene.collection.objects.link(cam)
    scene.camera = cam
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True)


# ----------------------------------------------------------------------------------------------- main


def _expected_px(path):
    """``..._2k.jpg`` -> 2048 (None if the name carries no resolution)."""
    m = re.search(r"_(\d+)k\.[A-Za-z0-9]+$", path)
    return int(m.group(1)) * 1024 if m else None


def verify_texture(entry, cache_root):
    """Open every map of a texture entry (and its 4k twins if fetched); return the measurements."""
    import numpy as np

    out = {}
    floats = {}
    for name, rel in entry["maps"].items():
        paths = [os.path.join(cache_root, rel)]
        hi = fa.local_file(rel, cache_root)
        if hi != paths[0]:
            paths.append(hi)
        for i, path in enumerate(paths):
            if path.lower().endswith((".jpg", ".jpeg", ".png")):
                w, h, mean = check_image_8bit(path)
                arr = None
            else:
                arr = load_float_image(path)
                h, w = arr.shape[:2]
            expected = _expected_px(path)
            if expected and expected not in (w, h):  # a few scans are a few pixels off square
                raise IOError("%s is %dx%d, expected %d px" % (path, w, h, expected))
            if i:  # the 4k twin only has to open
                continue
            if arr is not None:
                floats[name] = arr
            if name == "diffuse":
                out["resolution_px"] = [w, h]
                out["diffuse_mean_srgb"] = [int(round(c)) for c in mean]
            elif name == "roughness":
                out["roughness_mean"] = round(sum(mean) / 3.0 / 255.0, 3)
            elif name == "displacement" and arr is None:  # 8-bit fallback: only the mean is meaningful
                out["displacement"] = {"mean": round(sum(mean) / 3.0 / 255.0, 4)}
            elif name == "normal_gl" and arr is not None and float(arr[..., 2].mean()) < 0.5:
                raise IOError("%s does not look like a tangent-space normal map" % path)
    if "displacement" in floats:
        d = floats["displacement"][..., 0]
        lo, hi = (float(x) for x in np.percentile(d, [1.0, 99.0]))
        out["displacement"] = {"min": round(float(d.min()), 4), "max": round(float(d.max()), 4),
                               "mean": round(float(d.mean()), 4), "p1": round(lo, 4), "p99": round(hi, 4)}
        if "normal_gl" in floats and len(entry.get("tile_size_m", ())) == 2:
            scale, corr = fit_displacement_scale(d, floats["normal_gl"], entry["tile_size_m"])
            fitted = scale > 0.0  # zero or negative: the two maps do not describe the same surface
            out["displacement_fit"] = {"correlation": round(corr, 2),
                                       "reliable": bool(fitted and corr >= DISP_FIT_TRUSTED)}
            # None = "no scale could be measured"; --write then leaves no such key in the manifest.
            out["displacement_scale_m"] = round(scale, 4) if fitted else None
            out["relief_mm"] = round(scale * (hi - lo) * 1000.0, 1) if fitted else None
    return out


def verify_hdri(entry, cache_root):
    """Load an HDRI and find its sun."""
    img = load_float_image(os.path.join(cache_root, entry["file"]))
    h, w = img.shape[:2]
    if w != 2 * h:
        raise IOError("%s is %dx%d, not a 2:1 equirectangular image" % (entry["file"], w, h))
    return {"resolution_px": [w, h], "sun": find_sun(img)}


def verify_model(entry, cache_root, thumb_dir=None):
    """Import the model (and each texture variant), decode every texture; return the measurements."""
    thumb = os.path.join(thumb_dir, entry["id"] + ".png") if thumb_dir else None
    out = measure_model(entry, cache_root, thumb)
    for variant in entry.get("variants", {}):  # thumbnails are named <id>@<variant>.png
        thumb = os.path.join(thumb_dir, "%s@%s.png" % (entry["id"], variant)) if thumb_dir else None
        measured = measure_model(entry, cache_root, thumb, variant)
        if measured.get("cutout_materials") != out.get("cutout_materials"):  # would render as black cards
            raise IOError("variant %r lost its opacity map: cut-out materials %s, expected %s"
                          % (variant, measured.get("cutout_materials"), out.get("cutout_materials")))
    # Pillow pass over every texture: covers maps the .gltf does not reference, and 4k twins.
    for rel in entry["files"]:
        for path in sorted({os.path.join(cache_root, rel), fa.local_file(rel, cache_root)}):
            if path.lower().endswith((".jpg", ".jpeg", ".png")):
                check_image_8bit(path)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--manifest", default=fa.DEFAULT_MANIFEST)
    ap.add_argument("--cache", default=fa.DEFAULT_CACHE)
    ap.add_argument("--only", default=None, help="comma list of kinds: textures,hdris,models")
    ap.add_argument("--ids", default=None, help="comma list of asset ids to restrict to")
    ap.add_argument("--write", action="store_true", help="store the measurements in the manifest")
    ap.add_argument("--thumbs", default=None, metavar="DIR",
                    help="render <DIR>/<id>.png (and <id>@<variant>.png) for every model checked")
    ap.add_argument("--require-all", action="store_true",
                    help="treat entries that are not on disk (alternates not fetched) as failures instead of skipping")
    args = ap.parse_args(argv)

    cache_root = os.path.abspath(args.cache)
    if os.path.abspath(os.getcwd()).startswith(cache_root):
        ap.error("do not run this from inside the cache directory")
    kinds = tuple(k for k in fa.KINDS if args.only is None or k in args.only.split(","))
    only_ids = None if args.ids is None else set(args.ids.split(","))
    if args.thumbs:
        os.makedirs(args.thumbs, exist_ok=True)
    manifest = fa.load_manifest(args.manifest)
    checkers = {"textures": verify_texture, "hdris": verify_hdri,
                "models": lambda e, c: verify_model(e, c, args.thumbs)}
    ok = skipped = 0
    failed = []
    for kind, role, entry, _alt in fa.iter_entries(manifest, kinds, alternates=True):
        if only_ids is not None and entry["id"] not in only_ids:
            continue
        paths = fa.entry_paths(kind, entry)
        if not paths or not all(os.path.isfile(os.path.join(cache_root, p)) for p in paths):
            if args.require_all:
                failed.append((entry["id"], "files missing from the cache"))
                print("FAILED  %-8s %-38s files missing from the cache" % (kind, entry["id"]), flush=True)
            else:
                skipped += 1
            continue
        t0 = time.time()
        try:
            measured = checkers[kind](entry, cache_root)
        except Exception as e:  # keep going: report every broken asset in one run
            failed.append((entry["id"], e))
            print("FAILED  %-8s %-38s %s: %s" % (kind, entry["id"], type(e).__name__, e), flush=True)
            continue
        ok += 1
        if args.write:
            alternates = entry.pop("alternates", None)  # keep the runners-up last
            entry.update(measured)
            for key in [k for k, v in measured.items() if v is None]:  # not measurable: keep no stale value
                del entry[key]
            if alternates is not None:
                entry["alternates"] = alternates
        print("ok      %-8s %-38s %d files  %.1fs" % (kind, entry["id"], len(paths), time.time() - t0), flush=True)
    if args.write:
        fa.save_manifest(manifest, args.manifest)
    print("SUMMARY %d entries opened cleanly, %d failed, %d not on disk (skipped)%s" % (
        ok, len(failed), skipped, "; measurements written to %s" % args.manifest if args.write else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
