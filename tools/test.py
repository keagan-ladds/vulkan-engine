#!/usr/bin/env python3
"""Runs the tests a change needs, fastest first, and exits non-zero if any fail.

    python3 tools/test.py                 # tier 1 for what changed (uncommitted work, else the last commit)
    python3 tools/test.py --base origin/main   # ...for everything changed since the branch left main
    python3 tools/test.py --tier 0        # build (GCC) + layering + docs checks only
    python3 tools/test.py --all           # the whole testbed
    python3 tools/test.py --tier 2        # everything: the whole testbed and the editor on real projects
    python3 tools/test.py --testbed 'physics.vehicle*'   # just these
    python3 tools/test.py --list          # the testbed tests, and what a change would run
    python3 tools/test.py --dry-run       # print what it would run

Tiers:
  0  builds the testbed, check_layering.py, check_pins.py, check_docs.py --changed (about a minute)
  1  tier 0, then the testbed tests the changed paths touch, and tools/test_editor.py
     if they touch the editor                                            (seconds to minutes)
  2  tier 0, the whole testbed, tools/test_editor.py                     (before a merge)

The testbed tests the engine; no test looks at what a game's own content does.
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

EVERYTHING = ["*"]
RAY_TRACED = ["render.trace_noise_converges", "render.ray_traced_micromaps", "render.depth_prepass", "render.far_shadow_interval", "render.leaf_shadow_transmission", "render.reflected_materials", "render.water_shore"]  # testbed tests that run once more with --rt when they are picked

# What a changed path needs: (path glob, testbed globs). The first rule that matches decides: most specific first.
# A path no rule matches gets EVERYTHING; an empty rule means "the build and checks are enough".
RULES = [
    ("docs/*", []),
    ("*.md", []),
    ("tools/*", []),
    ("templates/*", []),
    (".vscode/*", []),
    (".github/*", []),
    (".git*", []),
    ("*CMakeLists.txt", []),
    ("cmake/*", []),
    ("engine/src/ve/physics/Collider.*", ["physics.*", "world.terrain_collider_edges"]),
    ("engine/src/ve/physics/*", ["physics.*", "anim.ragdoll*", "world.in_water", "gameplay.*"]),
    ("engine/src/ve/anim/*", ["anim.*", "render.skinned*"]),
    ("engine/src/ve/render/*", ["render.*"]),
    ("engine/src/ve/gfx/*", ["render.*"]),
    ("engine/shaders/*creature*", ["render.creatures"]),
    ("engine/shaders/*", ["render.*"]),
    ("effects/src/vfx/Particles.*", ["render.smoke*", "world.scene_emitter", "render.effects_in_view", "effects.rain_roof"]),
    ("effects/src/vfx/Fire.*", ["render.smoke*", "render.effects_in_view"]),
    ("effects/src/vfx/EffectBudget.*", ["effects.budget"]),
    ("effects/src/vfx/EffectVolumes.*", ["effects.volume*"]),
    ("effects/shaders/*fluid*", ["effects.volume*"]),
    ("effects/shaders/volume_*", ["effects.volume*"]),
    ("effects/src/vfx/EffectLayer*", ["effects.*", "audio.effect_sound"]),
    ("effects/src/vfx/EffectPieces.*", ["effects.debris", "effects.trail", "effects.moments"]),
    ("effects/src/vfx/EffectPlayer.*", ["effects.*", "net.session"]),
    ("effects/shaders/include/effect_volumes.glsl", ["effects.volume*"]),
    ("effects/src/vfx/Area.*", ["effects.area*"]),
    ("engine/shaders/include/ve_ground.glsl", ["effects.area_ground"]),
    ("effects/src/vfx/Wake.*", ["effects.wake", "effects.boat"]),
    ("effects/shaders/water_wake.*", ["effects.wake", "effects.boat"]),
    ("effects/shaders/include/vfx_wake.glsl", ["effects.wake", "effects.boat"]),
    ("effects/src/vfx/Effect*", ["effects.*"]),  # effect files (docs/31-effect-files.md)
    ("effects/shaders/*effect_*", ["effects.*"]),
    ("effects/examples/*", []),  # (tools/test_editor.py makes a copy of one)
    ("testbed/shaders/testbed_effect_*", ["effects.own_kinds"]),
    ("testbed/assets/effects/*", ["effects.playing"]),
    ("effects/src/vfx/Vfx.*", ["render.*", "effects.*", "world.scene_emitter"]),
    ("effects/*", ["render.*"]),
    ("engine/src/ve/world/Flock*", ["world.flock*", "render.creatures", "render.moving_instances"]),
    ("engine/src/ve/world/Grass.*", ["render.grass*"]),
    ("engine/src/ve/world/Water*", ["render.water*", "render.underwater", "world.in_water", "world.rivers"]),
    ("engine/src/ve/world/Foliage*", ["world.foliage*"]),
    ("engine/src/ve/world/Terrain*", ["world.*", "worldgen.on_terrain", "render.grass*", "render.water*"]),
    ("engine/src/ve/world/*", ["world.*", "render.impostor*", "render.wind*", "render.leaf*", "render.grass*"]),
    ("engine/src/ve/net/*", ["net.*"]),
    ("engine/src/ve/nav/*", ["nav.*"]),
    ("engine/src/ve/audio/*", ["audio.*"]),
    ("engine/src/ve/gameplay/*", ["gameplay.*", "scene.proxy_set", "scene.streaming"]),
    ("engine/src/ve/ui/*", ["editor.ui_scale", "project.video_settings"]),
    ("engine/src/ve/debug/*", []),
    ("engine/src/ve/app/Game*", ["project.*"]),
    ("engine/src/ve/app/Video*", ["project.*"]),
    ("engine/src/ve/app/Cook*", ["assets.*"]),
    ("engine/src/ve/core/Fault.*", ["project.*"]),
    ("engine/src/ve/core/Process.*", ["core.process", "net.session"]),
    ("engine/src/ve/core/Input.*", ["core.gamepad"]),
    # Everything leans on the rest of core, app, scene and assets.
    ("engine/*", EVERYTHING),
    ("sandbox/*", []),  # a game's own code and content: no test reads it
    ("testbed/src/tests/*.cpp", []),  # the tests in a changed test file run (testbed_tests_in)
    ("testbed/*", EVERYTHING),
    ("editor/*", ["editor.*"]),
    ("worldgen/editor/*", ["editor.world_builder"]),
    ("worldgen/src/ve/worldgen/Land*", ["worldgen.*", "editor.world_builder"]),
    ("worldgen/*", ["worldgen.*"]),
    ("veditor/*", ["project.*", "editor.*"]),
]
# A change here also runs tools/test_editor.py (the standalone editor on real projects).
EDITOR_PATHS = ["veditor/*", "editor/*", "effects/examples/*", "tools/test_editor.py", "engine/src/ve/app/Game*", "engine/src/ve/core/Fault.*", "engine/src/ve/core/Process.*"]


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
    globs = set()
    for p in paths:
        globs.update(next((tests for pattern, tests in RULES if fnmatch.fnmatch(p, pattern)), EVERYTHING))
        if p.startswith("testbed/src/tests/"):
            globs.update(testbed_tests_in(p))
    return ["*"] if "*" in globs else sorted(globs)


def run(name, cmd, cwd, env, timeout, log_dir, dry):
    print(f"--- {name}: {' '.join(cmd)}" + (f"  (in {cwd})" if cwd != ROOT else ""), flush=True)
    if dry:
        return True, 0.0, ""
    log = log_dir / f"{name}.log"
    start = time.time()
    if os.name == "nt" and cmd[0].startswith("./"):  # (Windows looks from this folder, not cwd, where testbed/ is a folder)
        cmd = [str(pathlib.Path(cwd) / (cmd[0][2:] + ".exe")), *cmd[1:]]
    try:
        with open(log, "w") as f:
            code = subprocess.run(cmd, cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT, timeout=timeout).returncode
    except subprocess.TimeoutExpired:
        code = "timeout"
    took = time.time() - start
    text = log.read_text(errors="replace")
    ok = code == 0
    lines = [l for l in text.splitlines()
             if re.search(r"\[testbed\] +FAIL|\[testbed\] done|\[test_editor\] +FAIL|^\S+:\d+:\d+: (error|warning):|^check_docs:|^layering", l)]
    print("\n".join("    " + l for l in lines[-40:]))
    print(f"    {'ok' if ok else 'FAILED'} ({took:.0f} s{', exit ' + str(code) if not ok else ''}; log {log})", flush=True)
    return ok, took, text


def headless(cmd):
    """Runs under xvfb-run when there is no display (the engine wants a window system even headless)."""
    if not os.environ.get("DISPLAY") and shutil.which("xvfb-run") and sys.platform.startswith("linux"):
        return ["xvfb-run", "-a", *cmd]
    return cmd


def check_editor(build, args, env, log_dir):
    """Builds the editor (veditor) and runs tools/test_editor.py. On Windows it is the Visual Studio build's (build-vs): only that one builds game code."""
    if os.name == "nt":
        build = ROOT / "build-vs"
        cmd = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "tools/vscode/msvc-cmake.ps1", "--build", "--preset", "msvc-release",
               "--target", "veditor", "veplayer", "--", "/m", "/v:minimal", "/nologo"]
    else:
        cmd = ["cmake", "--build", str(build), "--target", "veditor", "veplayer", "-j", str(os.cpu_count() or 4)]
    cache = build / "CMakeCache.txt"
    if not cache.exists() or not re.search(r"^Qt6_DIR:\w+=.*(?<!NOTFOUND)$", cache.read_text(errors="replace"), re.M):
        print(f"--- editor: NOT CHECKED ({build.name} isn't configured, or without Qt 6: docs/29-game-projects.md)")
        return []
    results = []
    if not args.no_build:
        results.append(("editor build", *run("editor-build", cmd, ROOT, env, 3600, log_dir, args.dry_run)[:2]))
        if not results[-1][1]:
            return results
    return results + [("editor", *run("editor", [sys.executable, "tools/test_editor.py", "--build-dir", str(build)], ROOT, env, 1200, log_dir, args.dry_run)[:2])]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tier", type=int, choices=[0, 1, 2], default=1)
    ap.add_argument("--base", help="select by changes since this ref's merge base (default: uncommitted work, else the last commit)")
    ap.add_argument("--all", action="store_true", help="the whole testbed, whatever changed")
    ap.add_argument("--testbed", action="append", default=[], metavar="GLOB", help="run these testbed tests (repeatable)")
    ap.add_argument("--build-dir", default=str(ROOT / "build"))
    ap.add_argument("--no-build", action="store_true", help="skip the build and the static checks")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    build = pathlib.Path(args.build_dir).resolve()
    explicit = bool(args.testbed)
    editor = False
    if explicit:
        globs = args.testbed
    elif args.tier == 2:
        globs, editor = EVERYTHING, True
    elif args.all:
        globs = EVERYTHING
    else:
        paths = changed_paths(args.base)
        globs = select(paths)
        editor = any(fnmatch.fnmatch(p, e) for p in paths for e in EDITOR_PATHS)
        print(f"changed: {len(paths)} path(s)" + (f" since {args.base}" if args.base else ""))
    if args.tier == 0 and not explicit:
        globs, editor = [], False

    if args.list:
        names = sorted(n for f in (ROOT / "testbed/src/tests").glob("*.cpp") for n in testbed_tests_in(f.relative_to(ROOT)))
        print(f"testbed tests ({len(names)}):", " ".join(names))
        print("this change would run:", " ".join(globs) or "no testbed test", "+ tools/test_editor.py" if editor else "")
        return 0

    log_dir = build / "test-logs"
    log_dir.mkdir(parents=True, exist_ok=True)
    results = []
    env = dict(os.environ)
    env.setdefault("VE_HEADLESS", "1")  # no window: one on screen would take the real mouse (VE_HEADLESS=0 shows it)
    if not args.no_build and not explicit:
        jobs = str(os.cpu_count() or 4)
        results.append(("build", *run("build", ["cmake", "--build", str(build), "--target", "testbed", "veworld", "-j", jobs],
                                      ROOT, env, 3600, log_dir, args.dry_run)[:2]))
        if not results[-1][1]:
            print("build failed: stopping")
            return 1
        results.append(("layering", *run("layering", [sys.executable, "tools/check_layering.py"], ROOT, env, 600, log_dir, args.dry_run)[:2]))
        results.append(("pins", *run("pins", [sys.executable, "tools/check_pins.py"], ROOT, env, 600, log_dir, args.dry_run)[:2]))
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
    if editor:
        results += check_editor(build, args, env, log_dir)

    print("\n=== summary")
    for name, ok, took in results:
        print(f"  {'ok    ' if ok else 'FAILED'} {name:20s} {took:6.0f} s")
    if not results:
        print("  nothing to run")
    return 0 if all(ok for _, ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
