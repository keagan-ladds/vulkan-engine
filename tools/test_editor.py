#!/usr/bin/env python3
"""Checks the editor (veditor) on real project folders, headless.

    python3 tools/test_editor.py                      # every check
    python3 tools/test_editor.py edit --shots out     # some of them, and write pictures
    python3 tools/test_editor.py --build-dir build    # the editor of another build (default: build-vs on Windows)

Projects are made in a temporary folder and removed afterwards. Checks that
don't depend on each other run side by side, three at most (each is a whole
engine on the GPU). docs/29-game-projects.md.
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zlib

ROOT = pathlib.Path(__file__).resolve().parent.parent


class Failed(Exception):
    pass


def expect(what, ok, detail=""):
    print(f"[test_editor]   {'ok  ' if ok else 'FAIL'} {what}" + (f": {detail}" if detail and not ok else ""), flush=True)
    if not ok:
        raise Failed(what)


class Env:
    def __init__(self, build, work, shots):
        end = ".exe" if os.name == "nt" else ""
        self.exe = build / "veditor" / f"veditor{end}"
        self.work, self.shots = work, shots

    def run(self, name, *args, timeout=240, program="veditor", **env):
        e = dict(os.environ, VE_HEADLESS="1", VE_FIXED_DT="0.0166667", VEDITOR_SETTINGS_DIR=str(self.work / f"settings-{name}"), **env)
        if self.shots:
            e["VEDITOR_SHOTS"] = str(self.shots)
        log = self.work / f"{name}.log"
        with open(log, "w") as f:
            code = subprocess.run([str(self.exe.with_stem(program)), *map(str, args)], env=e, stdout=f, stderr=subprocess.STDOUT, timeout=timeout, cwd=self.exe.parent).returncode
        text = log.read_text(errors="replace")
        if code not in (0, 1):  # (it died: 0xc0000005 = access violation, 0xc0000409 = corruption noticed)
            print(f"  {name}: ended with exit code {code & 0xffffffff:#x}", flush=True)
        for line in text.splitlines():
            if line.startswith("[veditor]") or "Fatal" in line or "Validation Error" in line:
                print(f"  {name}: {line}", flush=True)
        return code, text

    def new_project(self, name):
        folder = self.work / name
        code, text = self.run(f"new-{name}", "--new", folder, "Test Game")
        expect(f"{name}: project made", code == 0, text[-300:])
        return folder


def check_edit(env):
    """New project -> edit, play, stop, save -> reopen in a second run."""
    folder = env.new_project("edit project é")  # (a space and an accent in the path)
    expect("project files", all((folder / p).exists() for p in ("game.veproject", "assets/scenes/main.json", ".gitignore", "code", "shaders")))
    (folder / "assets/audio").mkdir(parents=True, exist_ok=True)
    for name, seconds in (("short", 0.3), ("long", 60)):  # (silence)
        with wave.open(str(folder / f"assets/audio/{name}.wav"), "wb") as w:
            w.setparams((1, 2, 8000, 0, "NONE", ""))
            w.writeframes(bytes(int(16000 * seconds)))
    code, text = env.run("edit", folder, VEDITOR_AUTOTEST="edit")
    expect("edit, play, stop, save", code == 0, text[-600:])
    saved = json.loads((folder / "assets/scenes/main.json").read_text(encoding="utf-8"))
    expect("the scene file has the new object", any(o["name"] == "Lamp" for o in saved["objects"]))
    (folder / "assets/scenes/damaged.json").write_text('{"objects": [')
    code, text = env.run("reopen", folder, VEDITOR_AUTOTEST="reopen")
    expect("reopen", code == 0, text[-600:])


def check_settings(env):
    """A scene's Environment and the project's settings, in the editor and in the player."""
    folder = env.new_project("settings")
    code, text = env.run("settings", folder, VEDITOR_AUTOTEST="settings")
    expect("they show at once and are saved", code == 0, text[-1500:])
    scene = json.loads((folder / "assets/scenes/foggy.json").read_text(encoding="utf-8"))
    air = next(o for o in scene["objects"] if o["type"] == "SceneEnvironment")
    expect("the scene file has the fog", abs(air["fields"]["fogDensity"] - 0.08) < 1e-6, str(air))
    project = json.loads((folder / "game.veproject").read_text(encoding="utf-8"))
    expect("the project file has the settings", project["passes"].get("Bloom") is False and project["renderer"]["temporalAA"] is True
           and project["renderer"]["sunShadowResolution"] == "1024" and project["window"] == {"width": 0, "height": 0, "mode": "borderless"}, str(project))


def with_code(env, name, *files):
    folder = env.new_project(name)
    for f in files:
        shutil.copy(ROOT / "veditor/testdata" / f, folder / "code" / f)
    return folder


def check_code(env):
    """A component in code/ is built and loaded, changed, broken and repaired while the editor runs."""
    folder = with_code(env, "code", "Spin.cpp")
    code, text = env.run("code", folder, VEDITOR_AUTOTEST="code", VEDITOR_AUTOTEST_PROJECT=str(folder))
    expect("code is built, reloaded, and its errors listed", code == 0, text[-1500:])


def check_faults(env):
    """Mistakes in game code switch the object off instead of ending the editor."""
    folder = with_code(env, "faults", "Mistakes.cpp")
    code, text = env.run("faults", folder, VEDITOR_AUTOTEST="faults", VEDITOR_AUTOTEST_PROJECT=str(folder))
    expect("mistakes are caught", code == 0, text[-1500:])


def check_play(env):
    """The game in its own process: crashes, abort, heap corruption, a hang."""
    folder = with_code(env, "play", "Mistakes.cpp")
    code, text = env.run("play", folder, VEDITOR_AUTOTEST="play", VEDITOR_AUTOTEST_PROJECT=str(folder))
    expect("whatever the game does, the editor goes on", code == 0, text[-1500:])
    # The editor dying: unsaved work and code that was just loading (written the way Session does).
    recovery = folder / ".ve/recovery"
    recovery.mkdir(exist_ok=True)
    expect("a normal end leaves nothing to recover", not list(recovery.iterdir()), str(list(recovery.iterdir())))
    scene = json.loads((folder / "assets/scenes/main.json").read_text(encoding="utf-8"))
    scene["objects"].append({"id": "00000000000000aa", "type": "GameObject", "name": "Unsaved"})
    (recovery / "scene.json").write_text(json.dumps({"path": "scenes/main.json", "scene": scene}))
    modules = sorted((folder / ".ve/modules").iterdir(), key=lambda p: int(p.name))
    (recovery / "loading-code.json").write_text(json.dumps({"module": str(modules[-1] / "game.dll")}))
    code, text = env.run("recover", folder, VEDITOR_AUTOTEST="recover", VEDITOR_AUTOTEST_PROJECT=str(folder))
    expect("the next start recovers", code == 0, text[-1500:])


def has_editor(file):
    """Whether a program or DLL contains the editor (a text of its menu, or the name of its class)."""
    data = file.read_bytes()
    return b"Save as prefab" in data or b"Editor@ve@@" in data


def pack_index(file):
    """The index of a .vepak, with the names of its files (ve/core/Pack.hpp); None before Python 3.14, which has no zstd."""
    try:
        from compression import zstd
    except ImportError:
        return None
    data = file.read_bytes()
    offset, stored = struct.unpack_from("<QQ", data, 8)
    return zstd.decompress(data[offset:offset + stored])


def check_project(env):
    """A project with code, the way a user opens it: it builds, its scene is whole, it plays in the view."""
    folder = with_code(env, "project", "Spin.cpp")
    code, text = env.run("project", folder, VEDITOR_AUTOTEST="project")
    expect("it opens, builds and plays", code == 0, text[-1500:])


def check_package(env):
    """The shipped game: one optimised program without the editor's DLL, that runs from another folder."""
    folder = with_code(env, "package", "Mistakes.cpp", "Spin.cpp")
    out = env.work / "shipped"
    code, text = env.run("package", "--package", folder, out)
    expect("packaged", code == 0, text[-1500:])
    names = sorted(p.name for p in out.iterdir())
    print("  package:", ", ".join(f"{p.name} ({p.stat().st_size / 1e6:.1f} MB)" for p in sorted(out.iterdir())), flush=True)
    programs = [n for n in names if n.endswith(".exe")]
    expect("one program and one archive", len(programs) == 1 and "data.vepak" in names, str(names))
    expect("no engine DLL, no reloading", "ve.dll" not in names and "game.dll" not in names, str(names))
    expect("the search for the editor finds it where it is", has_editor(env.exe))
    for f in (out / programs[0], env.exe.parent / "ve.dll", env.exe.parent / "veplayer.exe"):
        expect(f"no editor in {f.name}", not has_editor(f))
    files = pack_index(out / "data.vepak")
    if files is not None:
        expect("the engine's shaders without the editor's", b"shaders/standard.vert.spv" in files and b"shaders/editor_" not in files)
    # Away from the project, with nothing of Visual Studio or the SDK on the PATH.
    folder.rename(env.work / "moved-away")
    windows = os.environ["SystemRoot"]
    e = {k: v for k, v in os.environ.items() if k.upper() not in ("VULKAN_SDK", "VK_LAYER_PATH")}
    e |= {"PATH": f"{windows}\\system32;{windows}", "VE_HEADLESS": "1", "VE_TEST_GAME": "quit"}
    run = subprocess.run([str(out / programs[0])], env=e, cwd=out, capture_output=True, text=True, errors="replace", timeout=120)
    log = run.stdout + run.stderr
    expect("it runs", run.returncode == 0 and "TestGame: the scene is in place" in log, f"exit {run.returncode}\n{log[-1500:]}")
    expect("its code has every type", "unknown" not in log, log[-1500:])


def check_hub(env):
    """The start window comes up; a folder that isn't a project is explained there."""
    shot = (env.shots or env.work) / "hub.png"
    code, text = env.run("hub", env.work, VEDITOR_HUB_SHOT=str(shot))
    expect("the start window opens and closes", code == 0 and shot.exists(), text[-600:])


def write_assets(assets):
    """A model (a post), a texture and two sounds for the asset browser."""
    for kind in ("models", "textures", "audio"):
        (assets / kind).mkdir(parents=True, exist_ok=True)
    # The post: a box of 24 corners, so that every side has its own normal.
    half, height = 0.075, 1.27
    points, normals, indices = [], [], []
    for axis in range(3):
        for sign in (-1, 1):
            u, v = (axis + 1) % 3, (axis + 2) % 3
            first = len(points)
            for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                corner = [0, 0, 0]
                corner[axis], corner[u], corner[v] = sign, a * sign, b
                points.append((corner[0] * half, (corner[1] + 1) / 2 * height, corner[2] * half))
                normals.append([sign if i == axis else 0 for i in range(3)])
            indices += [first, first + 1, first + 2, first, first + 2, first + 3]
    parts = [struct.pack(f"<{3 * len(points)}f", *(c for p in points for c in p)), struct.pack(f"<{3 * len(normals)}f", *(c for n in normals for c in n)),
             struct.pack(f"<{len(indices)}I", *indices)]
    (assets / "models/fence_post.bin").write_bytes(b"".join(parts))
    (assets / "models/fence_post.gltf").write_text(json.dumps({
        "asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"name": "fence_post", "mesh": 0}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2, "material": 0}]}],
        "materials": [{"name": "FencePostWood", "pbrMetallicRoughness": {"metallicFactor": 0.0}}],
        "buffers": [{"uri": "fence_post.bin", "byteLength": sum(map(len, parts))}],
        "bufferViews": [{"buffer": 0, "byteOffset": sum(map(len, parts[:i])), "byteLength": len(p)} for i, p in enumerate(parts)],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(points), "type": "VEC3", "min": [-half, 0, -half], "max": [half, height, half]},
                      {"bufferView": 1, "componentType": 5126, "count": len(normals), "type": "VEC3"},
                      {"bufferView": 2, "componentType": 5125, "count": len(indices), "type": "SCALAR"}]}))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    side = 64  # (brown, in bands)
    rows = b"".join(b"\0" + bytes((150 + y % 8 * 6, 100 + y % 8 * 4, 70)) * side for y in range(side))
    (assets / "textures/mud_wall.png").write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", side, side, 8, 2, 0, 0, 0)) +
                                                   chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
    for name in ("footstep_dirt_0", "footstep_dirt_1"):  # (silence)
        with wave.open(str(assets / f"audio/{name}.wav"), "wb") as w:
            w.setparams((1, 2, 22050, 0, "NONE", ""))
            w.writeframes(bytes(2 * 4800))


def check_panels(env):
    """The editor's window: every panel, menus, docking, tools, keys and drops in the view."""
    folder = env.new_project("panels")
    write_assets(folder / "assets")
    with wave.open(str(folder / "assets/audio/long.wav"), "wb") as w:  # (a minute of silence)
        w.setparams((1, 2, 8000, 0, "NONE", ""))
        w.writeframes(bytes(16000 * 60))
    world = folder / "assets/worlds/isle"
    (world / "layout").mkdir(parents=True)
    (world / "world.json").write_text(json.dumps({
        "version": 1, "size": 1024, "seed": 4, "heightRange": [-20, 300], "seaLevel": 0, "lakes": True, "biomes": {"1": "Rock", "2": "Sand"},
        "layers": [{"id": "base", "op": "layoutElevation", "v": 1}, {"id": "valleys", "op": "streamPower", "v": 1, "strength": 0.5}]}))
    (world / "layout/land.json").write_text(json.dumps({
        "version": 1, "ground": {"height": 20, "biome": "Rock"}, "regions": [{"biome": "Sand", "along": "Valley", "width": 150}],
        "features": [{"name": "Valley", "type": "valley", "line": [[-515, -300, 40], [0, -250, 25.5], [515, -300, 10]], "width": 40},
                     {"name": "Table", "type": "plateau", "outline": [[-350, 150], [-100, 150], [-100, 350], [-350, 350]], "height": 60, "biome": "Sand", "biomeReach": 20},
                     {"name": "Rim", "type": "mountains", "border": [0, 75], "height": 120, "peaks": 40, "edge": 60},
                     {"name": "Pond", "type": "lake", "at": [350, -240], "radius": 75, "depth": 4}]}))
    code, text = env.run("panels", folder, VEDITOR_AUTOTEST="panels")
    expect("the panels show and change the project", code == 0, text[-1500:])


def check_effects(env):
    """Effects in the editor: open, place, play. Then the effect editor: make one, edit it, undo, save; a project's own layers and modules."""
    folder = with_code(env, "effects", "EffectKinds.cpp")
    shutil.copy(ROOT / "veditor/testdata/project_lift.comp", folder / "shaders/project_lift.comp")
    code, text = env.run("effects", folder, VEDITOR_AUTOTEST="effects")
    expect("effects are opened, placed and played", code == 0, text[-1500:])
    before = {p: p.read_bytes() for p in folder.rglob("*") if p.is_file() and ".ve" not in p.parts}
    own = {"VEDITOR_TEST_CODE": "1"} if env.exe.with_name("ve.dll").exists() else {}  # (the run above built the project's code)
    code, text = env.run("effect-editor", folder, program="vfxeditor", VEDITOR_AUTOTEST="effects", **own)
    expect("effects are made and edited", code == 0, text[-1500:])
    expect("with their shaders", "can't be used" not in text, text[-1500:])
    after = {p for p in folder.rglob("*") if p.is_file() and ".ve" not in p.parts}
    written = {p.relative_to(folder).as_posix() for p in after if before.get(p) != p.read_bytes()}
    expect("the effect editor writes effects and nothing else", written == {"assets/effects/spark.effect", "assets/effects/other.effect"}, str(written))


CHECKS = {"edit": check_edit, "settings": check_settings, "hub": check_hub, "panels": check_panels, "effects": check_effects}
NEEDS_CODE = {"code": check_code, "faults": check_faults, "play": check_play, "project": check_project, "package": check_package}  # (an MSVC build: ve.dll)
CHECKS |= NEEDS_CODE


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("checks", nargs="*", choices=[*CHECKS, []], help="default: all")
    ap.add_argument("--build-dir", default=str(ROOT / ("build-vs" if os.name == "nt" else "build")))
    ap.add_argument("--shots", help="folder for pictures")
    ap.add_argument("--keep", action="store_true", help="keep the temporary folder")
    args = ap.parse_args()
    shots = pathlib.Path(args.shots).resolve() if args.shots else None
    if shots:
        shots.mkdir(parents=True, exist_ok=True)
    work = pathlib.Path(tempfile.mkdtemp(prefix="veditor-test-"))
    env = Env(pathlib.Path(args.build_dir).resolve(), work, shots)
    if not env.exe.exists():
        sys.exit(f"test_editor.py: no {env.exe} (build the veditor target; it needs Qt 6)")

    checks = args.checks or list(CHECKS)
    if not (env.exe.parent / "ve.dll").exists():
        left = [c for c in checks if c in NEEDS_CODE]
        checks = [c for c in checks if c not in NEEDS_CODE]
        if left:
            print(f"[test_editor] not run: {', '.join(left)} (game code needs an editor built with MSVC)", flush=True)

    def one(name):
        start = time.time()
        try:
            CHECKS[name](env)
            return name, True, time.time() - start
        except (Failed, subprocess.TimeoutExpired, OSError, ValueError) as e:
            print(f"[test_editor] {name}: {e}", flush=True)
            return name, False, time.time() - start

    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        results = list(pool.map(one, checks))
    for name, ok, took in results:
        print(f"[test_editor] {'PASS' if ok else 'FAIL'} {name} ({took:.0f} s)")
    if args.keep or not all(ok for _, ok, _ in results):
        print(f"[test_editor] logs and projects: {work}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 0 if all(ok for _, ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main())
