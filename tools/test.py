#!/usr/bin/env python3
"""Runs the tests a change needs, fastest first, and exits non-zero if any fail.

    python3 tools/test.py                 # tier 1 for what changed (uncommitted work, else the last commit)
    python3 tools/test.py --base origin/main   # ...for everything changed since the branch left main
    python3 tools/test.py --tier 0        # build (GCC) + layering + docs checks only
    python3 tools/test.py --all           # tier 1 for everything: the whole testbed and every GPU-free suite
    python3 tools/test.py --tier 2        # everything, the GPU suites too (slow on a software GPU)
    python3 tools/test.py --suite vehicle --testbed 'physics.jeep*'   # just these
    python3 tools/test.py --list          # the suites, the testbed tests, and what a change would run
    python3 tools/test.py --dry-run       # print what it would run

Tiers:
  0  builds savanna + testbed, check_layering.py, check_docs.py --changed            (about a minute)
  1  tier 0, then the testbed tests and GPU-free autotest suites the changed paths
     touch (the SAVANNA_AUTOTEST=<suite> ones run without a GPU at a fixed frame time) (seconds to minutes)
  2  tier 0, the whole testbed, every suite including the GPU ones (render)          (an hour or more)

Logs: <build>/test-logs/<name>.log. docs/04-agent-handoff.md, "Testing", has the rules for adding tests.
"""
import argparse
import fnmatch
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent

# The autotest's suites (sandbox/src/AutoTest.cpp, AutoTest::suites()): name -> needs a real GPU.
SUITES = {"gameplay": False, "pickups": False, "physics": False, "vehicle": False, "ai": False, "render": True, "ui": False, "menu": False}
QUICK_SUITES = [s for s, gpu in SUITES.items() if not gpu]
EVERYTHING = (["*"], QUICK_SUITES)  # testbed globs, suites
RAY_TRACED = ["render.trace_noise_converges"]  # testbed tests that run once more with --rt when they are picked

# What a changed path needs: (path glob, testbed globs, autotest suites). Every rule that matches adds its tests.
# A path no rule matches gets EVERYTHING (tier 1's quick set); an empty rule means "the build and checks are enough".
RULES = [
    ("docs/*", [], []),
    ("*.md", [], []),
    ("tools/blender/militia/game_decals.py", ["render.road_decals"], []),
    ("tools/blender/militia/game_sign.py", ["render.road_sign"], []),
    ("tools/blender/jungle/export.py", ["render.jungle_plants"], []),
    ("tools/blender/jungle/plants.py", ["render.jungle_plants"], []),
    ("tools/blender/swamp/*", ["render.swamp_plants"], []),
    ("tools/blender/wildlife/*", ["render.creatures"], []),
    ("tools/blender/*", [], []),
    ("tools/*", [], []),
    ("templates/*", [], []),
    ("*CMakeLists.txt", [], []),
    ("cmake/*", [], []),
    ("engine/src/ve/physics/*", ["physics.*", "anim.ragdoll*"], ["gameplay", "physics", "vehicle"]),
    ("engine/src/ve/anim/*", ["anim.*", "render.skinned*"], ["gameplay", "physics"]),
    ("engine/src/ve/render/*", ["render.*"], ["gameplay", "render"]),
    ("engine/src/ve/gfx/*", ["render.*"], ["gameplay", "render"]),
    ("engine/shaders/*", ["render.*"], ["render"]),
    ("effects/*", ["render.*"], ["gameplay", "render"]),
    ("effects/src/vfx/Particles.*", ["world.scene_emitter"], []),
    ("effects/src/vfx/Vfx.cpp", ["world.scene_emitter"], []),
    ("engine/src/ve/world/*", ["render.impostor*", "render.wind*", "render.leaf*"], ["gameplay", "render"]),
    ("engine/src/ve/world/Terrain.*", ["world.image_stamp", "world.terrain_lod_holds", "world.spline_closest", "world.terrain_collider_edges", "worldgen.on_terrain"], []),
    ("engine/src/ve/physics/Collider.*", ["world.terrain_collider_edges"], []),
    ("engine/src/ve/scene/Prefab.*", ["scene.generated_prefab"], []),
    ("engine/src/ve/world/Flock*", ["world.flock*", "render.creatures", "render.moving_instances"], []),
    ("engine/src/ve/world/Grass.*", ["render.grass*"], []),
    ("engine/shaders/*creature*", ["render.creatures"], []),
    ("engine/src/ve/world/Water*", ["render.water_tessellation", "render.underwater", "render.water_foam", "render.water_shore", "render.water_surface_pass"], []),
    ("engine/src/ve/editor/*", ["editor.*"], []),
    ("engine/src/ve/net/*", ["net.*"], []),
    ("engine/src/ve/nav/*", ["nav.*"], ["gameplay", "ai"]),
    ("engine/src/ve/audio/*", [], ["gameplay"]),
    ("engine/src/ve/gameplay/*", [], ["gameplay", "pickups"]),
    ("engine/src/ve/ui/*", [], ["ui"]),
    ("engine/src/ve/debug/*", [], []),
    # Everything leans on these: the quick set.
    ("engine/src/ve/core/*", *EVERYTHING),
    ("engine/src/ve/app/*", *EVERYTHING),
    ("engine/src/ve/scene/*", *EVERYTHING),
    ("engine/src/ve/assets/*", *EVERYTHING),
    # The sandbox game.
    ("sandbox/src/ai/*", [], ["ai"]),
    ("sandbox/src/AutoTestAi.cpp", [], ["ai"]),
    ("sandbox/assets/ai/*", [], ["ai"]),
    ("sandbox/src/AutoTest.*", [], QUICK_SUITES),
    ("sandbox/src/Vehicles.*", ["physics.jeep*"], ["vehicle", "ai"]),
    ("sandbox/src/Player.*", [], ["gameplay", "vehicle", "ai"]),
    ("sandbox/src/Pickups.*", [], ["pickups"]),
    ("sandbox/src/MainMenu.*", [], ["ui", "menu"]),
    ("sandbox/src/Hud.*", [], ["ui", "vehicle", "ai"]),
    ("sandbox/src/*", [], ["gameplay"]),
    ("sandbox/shaders/*", ["render.shader_size"], ["render"]),
    ("sandbox/assets/prefabs/militia/jeep.prefab", ["physics.jeep*"], ["vehicle"]),
    ("sandbox/assets/models/militia/jeep*", ["physics.jeep*"], ["vehicle"]),
    ("sandbox/assets/textures/decals/*", ["render.road_decals"], []),
    ("sandbox/assets/models/militia/road_sign*", ["render.road_sign"], []),
    ("sandbox/assets/models/militia/tex/road_sign*", ["render.road_sign"], []),
    ("sandbox/assets/materials/militia/militia_road_sign*", ["render.road_sign"], []),
    ("sandbox/assets/scenes/militia_outpost.json", [], []),  # (not in the autotest: load it with SAVANNA_SCENE)
    ("sandbox/assets/*/wildlife/*", ["render.creatures"], []),
    ("sandbox/assets/scenes/tigerfish_river.json", [], []),  # (not in the autotest: load it with SAVANNA_SCENE)
    ("sandbox/assets/*/menu/*", [], ["menu"]),
    ("sandbox/assets/scenes/menu_valley.json", [], ["menu"]),
    ("sandbox/assets/terrain/menu_valley.png", [], ["menu"]),
    ("sandbox/assets/scenes/jungle.json", [], []),  # (not in the autotest: load it with SAVANNA_SCENE)
    ("sandbox/assets/models/village/*", ["render.village_bar", "render.village_homestead"], []),
    ("sandbox/assets/materials/village/*", ["render.village_bar", "render.village_homestead"], []),
    ("sandbox/assets/textures/village/*", ["render.village_bar", "render.village_homestead"], []),
    ("sandbox/assets/models/homestead/hills*", ["render.homestead_hills"], []),
    ("sandbox/assets/scenes/homestead_*.json", ["render.village_bar", "render.village_homestead"], []),  # (their look; not in the autotest: load them with SAVANNA_SCENE)
    ("sandbox/assets/scenes/dusty_heron.json", ["render.village_bar"], []),
    ("sandbox/assets/models/jungle/*", ["render.jungle_plants"], []),
    ("sandbox/assets/models/swamp/*", ["render.swamp_plants"], []),
    ("sandbox/assets/materials/swamp/*", ["render.swamp_plants"], []),
    ("sandbox/assets/textures/swamp/*", ["render.swamp_plants"], []),
    ("sandbox/assets/scenes/swamp_foliage.json", ["render.swamp_plants"], []),
    ("sandbox/assets/terrain/swamp_delta.png", ["render.swamp_plants"], []),
    ("sandbox/assets/materials/jungle/*", ["render.jungle_plants"], []),
    ("sandbox/assets/textures/jungle/*", ["render.jungle_plants"], []),
    ("sandbox/assets/worlds/*", ["worldgen.*"], []),
    ("sandbox/assets/scenes/erosion_example.json", [], []),  # (not in the autotest: load it with SAVANNA_SCENE)
    ("sandbox/assets/scenes/river_basin.json", [], []),
    ("sandbox/assets/*", [], ["gameplay"]),
    ("testbed/src/tests/*", [], []),  # the tests in a changed test file run (testbed_tests_in)
    ("testbed/*", ["*"], []),
    ("worldgen/editor/*", ["editor.world_builder"], []),
    ("worldgen/src/ve/worldgen/Land*", ["worldgen.*", "editor.world_builder"], []),
    ("worldgen/*", ["worldgen.*"], []),
    ("veditor/*", ["project.*", "editor.*"], []),
    ("engine/src/ve/app/Game*", ["project.*"], []),
    ("engine/src/ve/core/Fault.*", ["project.*"], []),
    ("engine/src/ve/core/Process.*", ["core.process"], []),
]
# A change here also runs tools/test_editor.py (the standalone editor on real projects).
EDITOR_PATHS = ["veditor/*", "tools/test_editor.py", "engine/src/ve/app/Game*", "engine/src/ve/core/Fault.*", "engine/src/ve/core/Process.*"]


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True, text=True).stdout.split()


def changed_paths(base):
    if base:
        merge_base = git("merge-base", "HEAD", base)
        if not merge_base:
            sys.exit(f"test.py: no merge base with {base}")
        paths = git("diff", "--name-only", merge_base[0])
    else:
        paths = git("diff", "--name-only", "HEAD")
    paths += git("ls-files", "--others", "--exclude-standard")
    if not paths and not base:  # nothing uncommitted: the last commit
        paths = git("diff", "--name-only", "HEAD~1", "HEAD")
    return sorted(set(paths))


def testbed_tests_in(path):
    """The TB_TEST names in a testbed test file."""
    try:
        text = (ROOT / path).read_text()
    except OSError:
        return []
    return re.findall(r'TB_TEST\(\s*\w+\s*,\s*"([^"]+)"', text)


def select(paths):
    globs, suites, why = set(), set(), {}
    for p in paths:
        matched = False
        for pattern, tb, at in RULES:
            if fnmatch.fnmatch(p, pattern):
                matched = True
                globs.update(tb)
                suites.update(at)
                if p.startswith("testbed/src/tests/"):
                    globs.update(testbed_tests_in(p))
                for s in at:
                    why.setdefault(s, p)
                break  # the first matching rule decides (most specific first)
        if not matched:
            globs.update(EVERYTHING[0])
            suites.update(EVERYTHING[1])
            for s in EVERYTHING[1]:
                why.setdefault(s, p)
    return sorted(globs), [s for s in SUITES if s in suites], why


def run(name, cmd, cwd, env, timeout, log_dir, dry):
    print(f"--- {name}: {' '.join(cmd)}" + (f"  (in {cwd})" if cwd != ROOT else ""), flush=True)
    if dry:
        return True, 0.0, ""
    log = log_dir / f"{name}.log"
    start = time.time()
    try:
        with open(log, "w") as f:
            code = subprocess.run(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT, timeout=timeout).returncode
    except subprocess.TimeoutExpired:
        code = "timeout"
    took = time.time() - start
    text = log.read_text(errors="replace")
    ok = code == 0
    lines = [l for l in text.splitlines()
             if re.search(r"\[autotest\] (summary|failed)|\[testbed\] +FAIL|\[testbed\] done|^\S+:\d+:\d+: (error|warning):|^check_docs:|^layering", l)]
    print("\n".join("    " + l for l in lines[-40:]))
    print(f"    {'ok' if ok else 'FAILED'} ({took:.0f} s{', exit ' + str(code) if not ok else ''}; log {log})", flush=True)
    return ok, took, text


def headless(cmd):
    """Runs under xvfb-run when there is no display (the engine wants a window system even headless)."""
    if not os.environ.get("DISPLAY") and shutil.which("xvfb-run") and sys.platform.startswith("linux"):
        return ["xvfb-run", "-a", *cmd]
    return cmd


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tier", type=int, choices=[0, 1, 2], default=1)
    ap.add_argument("--base", help="select by changes since this ref's merge base (default: uncommitted work, else the last commit)")
    ap.add_argument("--all", action="store_true", help="tier 1 for everything, whatever changed")
    ap.add_argument("--gpu", action="store_true", help="tier 1 also runs the GPU suites the change touches")
    ap.add_argument("--suite", action="append", default=[], choices=list(SUITES), help="run this autotest suite (repeatable)")
    ap.add_argument("--testbed", action="append", default=[], metavar="GLOB", help="run these testbed tests (repeatable)")
    ap.add_argument("--build-dir", default=str(ROOT / "build"))
    ap.add_argument("--no-build", action="store_true", help="skip the build and the static checks")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    build = pathlib.Path(args.build_dir).resolve()
    explicit = bool(args.suite or args.testbed)
    if explicit:
        editor = False
        globs, suites, why = args.testbed, [s for s in SUITES if s in args.suite], {}
    elif args.tier == 2:
        globs, suites, why = ["*"], list(SUITES), {}
    elif args.all:
        globs, suites, why = list(EVERYTHING[0]), list(EVERYTHING[1]), {}
    else:
        paths = changed_paths(args.base)
        globs, suites, why = select(paths)
        editor = any(fnmatch.fnmatch(p, e) for p in paths for e in EDITOR_PATHS)
        print(f"changed: {len(paths)} path(s)" + (f" since {args.base}" if args.base else ""))
    editor = (editor or args.tier == 2) and args.tier != 0 and not explicit
    skipped_gpu = []
    if args.tier == 1 and not explicit and not args.gpu:
        skipped_gpu = [s for s in suites if SUITES[s]]
        suites = [s for s in suites if not SUITES[s]]
    if args.tier == 0:
        globs, suites = [], []

    if args.list:
        print("autotest suites (SAVANNA_AUTOTEST=<name>):", ", ".join(f"{s}{' (GPU)' if g else ''}" for s, g in SUITES.items()))
        names = sorted(n for f in (ROOT / "testbed/src/tests").glob("*.cpp") for n in testbed_tests_in(f.relative_to(ROOT)))
        print(f"testbed tests ({len(names)}):", " ".join(names))
        print("this change would run: testbed", globs or "-", "suites", suites or "-",
              f"(GPU suites left to --gpu / tier 2: {skipped_gpu})" if skipped_gpu else "")
        for s, p in why.items():
            print(f"  {s}: because of {p}")
        return 0

    log_dir = build / "test-logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    results = []
    env = dict(os.environ)
    if not args.no_build and not explicit:
        jobs = str(os.cpu_count() or 4)
        results.append(("build", *run("build", ["cmake", "--build", str(build), "--target", "savanna", "testbed", "veworld", *(["veditor"] if editor else []), "-j", jobs],
                                      ROOT, env, 3600, log_dir, args.dry_run)[:2]))
        if not results[-1][1]:
            print("build failed: stopping")
            return 1
        results.append(("layering", *run("layering", [sys.executable, "tools/check_layering.py"], ROOT, env, 600, log_dir, args.dry_run)[:2]))
        docs_cmd = [sys.executable, "tools/check_docs.py", "--changed"] + (["--base", args.base] if args.base else [])
        if shutil.which("doxygen"):
            results.append(("docs", *run("docs", docs_cmd, ROOT, env, 600, log_dir, args.dry_run)[:2]))
        else:
            print("--- docs: skipped (no doxygen)")
    if globs:
        results.append(("testbed", *run("testbed", headless(["./testbed", "--test", *globs]), build / "testbed", env, 3600, log_dir,
                                        args.dry_run)[:2]))
    traced = [n for n in RAY_TRACED if any(fnmatch.fnmatch(n, g) for g in globs)]
    if traced:
        results.append(("testbed:rt", *run("testbed-rt", headless(["./testbed", "--rt", "--test", *traced]), build / "testbed", env,
                                           600, log_dir, args.dry_run)[:2]))
    for s in suites:
        e = dict(env, SAVANNA_AUTOTEST=s, VE_HEADLESS="1")
        results.append((f"autotest:{s}", *run(f"autotest-{s}", headless(["./savanna"]), build / "bin", e,
                                               14400 if SUITES[s] else 900, log_dir, args.dry_run)[:2]))

    if editor:
        results.append(("editor", *run("editor", [sys.executable, "tools/test_editor.py", "--build-dir", str(build)], ROOT, env, 1200, log_dir,
                                       args.dry_run)[:2]))

    print("\n=== summary")
    for name, ok, took in results:
        print(f"  {'ok    ' if ok else 'FAILED'} {name:20s} {took:6.0f} s")
    if not results:
        print("  nothing to run")
    if skipped_gpu:
        print(f"  (not run: GPU suites {', '.join(skipped_gpu)}: --gpu or --tier 2 runs them)")
    return 0 if all(ok for _, ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
