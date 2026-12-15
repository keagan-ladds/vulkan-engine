"""Assemble the homestead: detailed parts where a module exists, grey blockout proxies for the rest.

Each of the six parts (see blockout.PARTS) has a grey proxy in blockout.py and, once it is
modelled, a detail module named in DETAIL_MODULES that exposes::

    build(scene=None) -> list of the objects it added

Optional hooks a detail module may also expose, used when its part is detailed:

    environment.setup_lighting(scene) -> dict   replaces blockout.setup_lighting (same return shape)
    environment.setup_post(scene)               adds the final grade; only called for the last stage

Usage (from this directory; set HOMESTEAD_THREADS=4 only when no other render is running)::

    python3 scene.py --detailed walls,openings --camera S1 --res 960x540 --samples 48 --out /path/x.png
    python3 scene.py --detailed structure,roof,walls,openings,props,environment --camera S2,S3,S5 --post \
        --out '/path/view_{camera}.png'   # several views from one build
    python3 scene.py --stage 2          # progress frame 02, hero camera, full size
    python3 scene.py --stage all        # every progress frame whose modules exist

The hero camera, sun and colour management are identical in every frame (blockout.setup_hero),
so the progress frames differ only in what has been detailed.
"""

import argparse
import importlib
import os
import sys
import time

import bpy

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as hs          # noqa: E402
import layout as L           # noqa: E402
import blockout as bo        # noqa: E402

DETAIL_MODULES = {"walls": "walls", "structure": "timber", "roof": "roof", "openings": "openings",
                  "props": "props", "environment": "environment"}

# Progress frames after the blockout (01a, 01b), in building order (frame, roof, walls, ...):
# number, file slug, parts detailed in that frame.
STAGES = (
    (2, "timber", ("structure",)),
    (3, "roof", ("structure", "roof")),
    (4, "walls", ("structure", "roof", "walls")),
    (5, "openings", ("structure", "roof", "walls", "openings")),
    (6, "props", ("structure", "roof", "walls", "openings", "props")),
    (7, "environment", ("structure", "roof", "walls", "openings", "props", "environment")),
    (8, "final", ("structure", "roof", "walls", "openings", "props", "environment")),
)
FINAL_STAGE = 8                                   # the only stage that gets the grade (setup_post)
PROGRESS_DIR = os.path.join(bo.out_dir(), "progress")       # $HOMESTEAD_OUT/progress
STAGE_QUALITY = "final"                           # common.QUALITY_PRESETS key of the progress frames
STAGE_RESOLUTION = (1920, 1080)


def detail_module(part: str):
    """The detail module of ``part``, or ``None`` when it has not been written yet."""
    path = os.path.join(HERE, DETAIL_MODULES[part] + ".py")
    return importlib.import_module(DETAIL_MODULES[part]) if os.path.exists(path) else None


def build_scene(detailed=(), scene=None, reset=True) -> dict:
    """Build every part: the detail module for the parts named in ``detailed``, grey proxies otherwise.

    Args:
        detailed: part names (blockout.PARTS; ``"timber"`` is accepted for ``"structure"``).
            A named part whose module does not exist yet raises ``FileNotFoundError``.
        scene: scene to build in; default a freshly reset one.
        reset: empty the file first (common.reset_scene). Pass False to add to what is there.

    Returns ``{part: [objects]}`` for all six parts.
    """
    if reset:
        scene = hs.reset_scene()
    scene = scene or bpy.context.scene
    detailed = bo.normalise_parts(detailed) if detailed else ()
    built = bo.build_blockout([p for p in bo.PARTS if p not in detailed], scene) if len(detailed) < len(bo.PARTS) else {}
    for part in detailed:
        module = detail_module(part)
        if module is None:
            raise FileNotFoundError("no detail module for %r yet (%s.py)" % (part, DETAIL_MODULES[part]))
        built[part] = list(module.build(scene) or [])
    return built


def render_view(path, detailed=(), camera="S1", samples=None, resolution=(960, 540), quality="preview",
                post=False, scene=None) -> dict:
    """Render ``camera`` of the scene that is already built to ``path`` (PNG).

    Args:
        detailed: the parts that were built detailed; decides which lighting and post hooks run.
        camera: a layout camera name, ``"S1"`` (hero) ... ``"S5"``.
        samples: overrides the preset's sample count.
        quality: a common.QUALITY_PRESETS key (``"draft"``, ``"preview"``, ``"final"``, ``"hero"``).
        post: apply the final grade (environment.setup_post when it exists, else common.setup_post).

    Returns the dict of common.render with ``light`` added.
    """
    scene = scene or bpy.context.scene
    detailed = bo.normalise_parts(detailed) if detailed else ()
    bo._remove_rig(scene)
    hs.setup_cycles(scene, quality, samples=samples, resolution=resolution)
    hs.clear_post(scene)
    env = detail_module("environment") if "environment" in detailed else None
    light = env.setup_lighting(scene) if env is not None and hasattr(env, "setup_lighting") else bo.setup_lighting(scene)
    cam = bo.add_layout_camera(camera, scene)
    if post:
        if env is not None and hasattr(env, "setup_post"):
            env.setup_post(scene)
        else:
            hs.setup_post(scene)
    stats = hs.render(scene, path, camera=cam)
    stats["light"] = light
    return stats


def render_stage(number: int, samples=None, resolution=STAGE_RESOLUTION, out_dir=PROGRESS_DIR) -> str:
    """Build and render progress frame ``number`` from the hero camera; returns the file path."""
    stage = {n: (slug, parts) for n, slug, parts in STAGES}[number]
    slug, parts = stage
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "%02d_%s.png" % (number, slug))
    t0 = time.time()
    build_scene(parts)
    stats = render_view(path, parts, L.HERO_CAMERA.name, samples, resolution, STAGE_QUALITY, post=number == FINAL_STAGE)
    print("stage %02d %s: %.0f s render, %.0f s total -> %s" % (number, slug, stats["seconds"], time.time() - t0, path))
    return path


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--detailed", default="", help="comma-separated parts to build detailed (default none: all grey)")
    ap.add_argument("--camera", default=L.HERO_CAMERA.name,
                    help="layout camera: S1 (hero), S2, S3, S4a, S4b, S4c, S5; several separated by commas, or 'all', "
                         "render from one build")
    ap.add_argument("--res", default="960x540", help="WIDTHxHEIGHT (default 960x540)")
    ap.add_argument("--samples", type=int, default=None, help="samples (default: the preset's)")
    ap.add_argument("--quality", default="preview", choices=sorted(hs.QUALITY_PRESETS), help="quality preset")
    ap.add_argument("--post", action="store_true", help="apply the final grade")
    ap.add_argument("--out", default="", help="output PNG (default $HOMESTEAD_OUT/renders/scene_<camera>.png); with "
                                              "several cameras it must contain {camera}")
    ap.add_argument("--stage", default="", help="render progress frame N (2..8) or 'all' at full size instead")
    ap.add_argument("--save-blend", default="", help="also save the assembled scene to this .blend")
    args = ap.parse_args(argv)

    if args.stage:
        numbers = [n for n, _, parts in STAGES if all(detail_module(p) for p in parts)] if args.stage == "all" else [int(args.stage)]
        for number in numbers:
            render_stage(number, samples=args.samples)
        return 0
    parts = [p for p in args.detailed.split(",") if p]
    width, height = (int(v) for v in args.res.lower().split("x"))
    cameras = sorted(L.CAMERAS) if args.camera == "all" else [c for c in args.camera.split(",") if c]
    unknown = [c for c in cameras if c not in L.CAMERAS]
    if unknown or not cameras:
        ap.error("unknown camera %s (have %s)" % (", ".join(unknown) or "''", ", ".join(sorted(L.CAMERAS))))
    pattern = args.out or os.path.join(bo.out_dir(), "renders", "scene_{camera}.png")
    if len(cameras) > 1 and "{camera}" not in pattern:
        ap.error("--out must contain {camera} when several cameras are rendered")
    t0 = time.time()
    built = build_scene(parts)
    print("built %d objects in %.0f s" % (sum(len(v) for v in built.values()), time.time() - t0), flush=True)
    for camera in cameras:
        out = pattern.replace("{camera}", camera)
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        stats = render_view(out, parts, camera, args.samples, (width, height), args.quality, args.post)
        print("%s %dx%d: %.0f s render -> %s" % (camera, width, height, stats["seconds"], out), flush=True)
    if args.save_blend:
        print("saved", hs.save_blend(args.save_blend))
    return 0


if __name__ == "__main__":
    sys.exit(main())
