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

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from mcp_client import Client, ToolError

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
    out = folder / ".ve/build/out"  # (as if the project was copied from a place that is gone, with its build)
    out.mkdir(parents=True, exist_ok=True)
    (out / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=C:/somewhere/else/.ve/build\n")
    (out / "build.ninja").write_text("rule nothing\n")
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


def has_agents(file):
    """Whether a program or DLL contains the agents' tools (a text of theirs, or of the pipe's)."""
    data = file.read_bytes()
    return b"editor_start" in data or b"modelcontextprotocol" in data or b"VEDITOR_MCP" in data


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
    expect("the search for the editor finds it where it is", has_editor(env.exe) and has_agents(env.exe))
    for f in (out / programs[0], env.exe.parent / "ve.dll", env.exe.parent / "veplayer.exe"):
        expect(f"no editor in {f.name}", not has_editor(f))
        expect(f"nothing for AI agents in {f.name}", not has_agents(f))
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


def panels_project(env, name):
    """A project with something of each kind in its assets."""
    folder = env.new_project(name)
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
    return folder


def check_panels(env):
    """The editor's window: every panel, menus, docking, tools, keys and drops in the view."""
    code, text = env.run("panels", panels_project(env, "panels"), VEDITOR_AUTOTEST="panels")
    expect("the panels show and change the project", code == 0, text[-1500:])


def check_agents(env):
    """AI agents reach everything: each command, panel, control, type and field of the editor (docs/33-ai-agents.md)."""
    code, text = env.run("agents", panels_project(env, "agents"), VEDITOR_AUTOTEST="agents")
    expect("agents reach everything there is", code == 0, "\n".join(l for l in text.splitlines() if "can't reach" in l) or text[-1500:])


def fails(client, says, tool, **arguments):
    """Whether a tool refuses, with these words in its reason."""
    try:
        client.call(tool, **arguments)
    except ToolError as e:
        return says in str(e)
    return False


def check_mcp(env):
    """An MCP client works a headless editor: change, undo, code, dialogs, play, pictures, a video, a world."""
    folder = panels_project(env, "mcp")
    vemcp = env.exe.with_name(env.exe.name.replace("veditor", "vemcp"))
    e = dict(os.environ, VEDITOR_SETTINGS_DIR=str(env.work / "settings-mcp"))
    e.pop("VE_HEADLESS", None)
    is_jpeg = lambda p: p[0] == "image/jpeg" and p[1][:3] == b"\xff\xd8\xff" and len(p[1]) > 3000
    with open(env.work / "mcp.log", "w") as log, Client(vemcp, folder, e, log=log) as c:
        expect("a client connects", c.server["protocolVersion"] == "2025-11-25" and "scene_edit" in c.tools)
        expect("no editor is open yet", c.call("editor_status")["open"] is False and fails(c, "editor_start", "scene_read"))
        began = c.call("editor_start", headless=True)
        expect("it starts the editor", began["started"] and began["headless"] and began["scene"]["path"] == "scenes/main.json", str(began))
        c.call("wait", until="idle", seconds=200)

        # --- The scene, as one undo step
        made = c.call("scene_edit", label="Light the crate", operations=[
            {"op": "create", "name": "Lamp", "position": [2, 3, 0], "components": [{"type": "PointLight", "fields": {"intensity": 5}}], "as": "lamp"},
            {"op": "place", "asset": "models/fence_post.gltf", "position": [3, 0, 0], "name": "Post"},
            {"op": "set", "object": "$lamp", "fields": {"PointLight.color": [1, 0, 0]}}])
        lamp = made["results"][0]["id"]
        light = lambda: next(k["fields"] for k in c.call("object_read", objects=[lamp])["objects"][0]["components"] if k["type"] == "PointLight")
        expect("objects are made and set", light()["intensity"] == 5 and light()["color"] == [1, 0, 0])
        expect("a mistake changes nothing", fails(c, "has to be one of", "scene_edit", operations=[
            {"op": "delete", "objects": [lamp]}, {"op": "set", "object": "Crate", "fields": {"PrimitiveRenderer.shape": "Bubble"}}]) and light()["intensity"] == 5)
        expect("undo takes the whole call back", c.call("undo")["undone"] == ["Light the crate"] and fails(c, "no object", "object_read", objects=[lamp]) and fails(c, "no object", "object_read", objects=["Post"]))
        c.call("undo", redo=True)
        expect("redo brings it back", light()["intensity"] == 5)
        c.call("select", objects=[lamp])
        shown = [k for k in c.call("panel_read", panel="inspector")["controls"] if isinstance(k, dict) and k.get("label") == "Brightness"]
        expect("the inspector shows it", len(shown) == 1 and shown[0]["value"] == 5, str(shown))
        c.call("panel_act", panel="inspector", control=shown[0]["id"], value=7)
        expect("a panel's field changes it, undoable", light()["intensity"] == 7 and c.call("undo") and light()["intensity"] == 5)

        # --- A command with a file dialog; files stay in the project
        c.call("select", objects=["Crate"])
        asked = c.call("command_run", id="edit.savePrefab")
        expect("a command's dialog comes back at once", "file" in asked.get("dialog", {}), str(asked))
        expect("other tools say that it waits", fails(c, "dialog", "scene_read"))
        expect("a file outside the project is refused", fails(c, "isn't inside", "dialog", set={"file": str(env.work / "outside.prefab")}, press="Save"))
        c.call("dialog", set={"file": "prefabs/crate.prefab"}, press="Save")
        expect("the dialog is answered", (folder / "assets/prefabs/crate.prefab").exists() and c.call("editor_status").get("dialog") is None)
        for path in ("../game.veproject", str(env.work / "x.material"), "materials/../../x.material"):
            expect(f"no asset outside the project ({path[:12]}...)", fails(c, "isn't inside", "asset_write", path=path, create=True))
        rows = c.call("panel_act", panel="hierarchy", control="hierarchyTree", action="menu", item="Crate")
        expect("a menu too", "Duplicate" in json.dumps(rows.get("dialog", {})), str(rows))
        c.call("dialog", choose="Duplicate")
        expect("what is chosen in it is done", len(c.call("scene_read", search="Crate")["objects"]) == 2 and c.call("undo")["undone"] and len(c.call("scene_read", search="Crate")["objects"]) == 1)
        c.call("asset_write", path="materials/red.material", create=True)
        content = c.call("asset_read", path="materials/red.material", describe=True)
        c.call("asset_read", path="prefabs/crate.prefab", picture=True)
        expect("a material is made and described; a prefab has a picture", content["fields"] and c.pictures and (folder / "assets/materials/red.material").exists(), str(content)[:300])

        layers = c.call("types", search="Sprites")["parts"]
        expect("the parts of files are listed", "Sprites" in json.dumps(layers), str(layers))
        expect("a wrong type's name says what is like it", fails(c, "Sprites", "types", names=["Sprite"]))
        odd = c.call("asset_write", path="effects/odd.effect", create=True, values={"layers": [{"type": "Nonsense", "fields": {}}, {"type": "Sprites", "fields": {"bogus": 1}}]})
        expect("what means nothing is said", "Nonsense" in str(odd.get("warnings")) and "bogus" in str(odd.get("warnings")), str(odd.get("warnings")))

        # --- Pictures and a video
        shot = c.call("screenshot", position=[8, 5, 12], target="Crate", width=640, save=True)
        expect("a picture from any place", shot["size"] == [640, 360] and is_jpeg(c.pictures[0]) and pathlib.Path(shot["file"]).is_relative_to(folder / ".ve/captures"), str(shot))
        both = [c.begin("tools/call", {"name": "screenshot", "arguments": {"position": [x, 5, 12], "target": "Crate", "width": 320}}) for x in (8, -8)]
        places = [json.loads(c.answer(b)["result"]["content"][0]["text"])["camera"]["position"][0] for b in both]
        expect("pictures asked for at once take turns", places == [8, -8], str(places))
        broken = folder / "assets/materials/broken.material"
        broken.write_text('{"roughness": 0.5,,}')
        expect("a broken file isn't written over", fails(c, "valid JSON", "asset_read", path="materials/broken.material") and fails(c, "valid JSON", "asset_write", path="materials/broken.material", values={"roughness": 1}) and ",," in broken.read_text())
        expect("only the choices there are", fails(c, "one of", "scene_file", action="new", unsaved="Save"))
        (folder / "assets/scenes/other.json").write_text('{"objects": []}')
        expect("another scene isn't saved over unasked", fails(c, "overwrite", "scene_file", action="save", path="scenes/other.json"))
        expect("nor is a hidden stream written", fails(c, "file's name", "scene_file", action="save", path="scenes/a.json:b.json"))
        c.call("screenshot", interface=True)
        expect("a picture of the view", is_jpeg(c.pictures[0]))

        # --- Play: the crate falls, keys reach the game, stop puts it back
        height = lambda: c.call("object_read", objects=["Crate"])["objects"][0]["position"][1]
        before = height()
        expect("it plays", c.call("play", action="start")["mode"] == "play")
        video = c.call("video", seconds=1.5, fps=20, width=480, frames=3, input=[{"keys": ["W"], "seconds": 0.5}, {"move": [40, 0], "seconds": 0.2}])
        data = pathlib.Path(video["file"]).read_bytes()
        expect("a video of the game", video["frames"] == 30 and len(c.pictures) == 3 and all(map(is_jpeg, c.pictures)), str(video))
        expect("... in a file that players read", data[:4] == b"RIFF" and data[8:12] == b"AVI " and struct.unpack("<I", data[4:8])[0] == len(data) - 8 and data.count(b"00dc") == 60)
        both = [c.begin("tools/call", {"name": "play", "arguments": {"action": "step", "frames": 20}}), c.begin("tools/call", {"name": "video", "arguments": {"seconds": 0.5, "fps": 20}})]
        expect("a step and a video at once take turns", all(not c.answer(b)["result"].get("isError") for b in both))
        from_ = c.call("play", action="resume")["gameTime"]
        time.sleep(1)
        passed = c.call("play", action="resume")["gameTime"] - from_
        expect("and time is real again", 0.5 < passed < 2.0, str(passed))
        expect("the game went on", height() < before - 0.5, f"{before} -> {height()}")
        c.call("input", steps=[{"keys": ["Space"], "seconds": 0.1}])
        expect("a key that isn't one", fails(c, "no key", "input", steps=[{"keys": ["Sapce"]}]))
        c.call("play", action="pause")
        held = c.call("play", action="step", frames=6)
        time.sleep(0.2)
        expect("pause and step", held["paused"] and abs(c.call("play", action="pause")["gameTime"] - held["gameTime"]) < 1e-6)
        expect("stop puts the scene back", c.call("play", action="stop")["mode"] == "edit" and abs(height() - before) < 1e-4 and light()["intensity"] == 5)
        c.call("scene_file", action="save")
        expect("the scene is saved", "Lamp" in (folder / "assets/scenes/main.json").read_text(encoding="utf-8"))

        # --- The described land
        c.call("world_edit", action="open", world="isle")
        land = c.call("world_read")
        expect("a world is read", land["world"] == "isle" and len(land["land"]["features"]) == 4, str(land)[:300])
        c.call("world_edit", land_patch=[{"op": "replace", "path": "/features/3/radius", "value": 90}])
        expect("changed", c.call("world_read")["land"]["features"][3]["radius"] == 90)
        c.call("world_edit", action="undo")
        expect("and undone", c.call("world_read", picture=True)["land"]["features"][3]["radius"] == 75 and c.pictures)

        # --- The project's code: what it adds is there without a word about it in the editor's agent code
        if (env.exe.parent / "ve.dll").exists():
            shutil.copy(ROOT / "veditor/testdata/Spin.cpp", folder / "code/Spin.cpp")
            built = c.call("wait", until="code", seconds=200)
            spin = c.call("types", names=["Spin"])
            expect("a new component of the game is there", built["done"] and "speed" in json.dumps(spin), str(built)[:600] + str(spin)[:300])
            (folder / "code/Spin.cpp").write_text("#error broken on purpose\n")
            c.call("wait", until="code", seconds=200)
            wrong = c.call("problems", build=True)["problems"]
            expect("its errors have a file and a line", any(p.get("line") == 1 and "Spin.cpp" in p.get("file", "") for p in wrong), str(wrong)[:600])

        # --- A second client, of the protocol's newer revision, at the same time
        with Client(vemcp, folder, e, modern=True) as other:
            expect("two clients, two revisions", other.call("editor_status")["open"] and other.server["resultType"] == "complete")
        expect("a cancelled call doesn't come back", cancelled(c))
        c.call("command_run", id="exit")
    expect("the editor ended", ends(folder))


def cancelled(c):
    waits = c.begin("tools/call", {"name": "wait", "arguments": {"seconds": 60}})
    time.sleep(0.3)
    c.send({"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": waits}})
    start = time.time()
    c.call("editor_status")
    return time.time() - start < 20


def ends(folder, seconds=40):
    """Whether the project's editor is gone within this time: its file for the agents is."""
    for _ in range(seconds * 5):
        if not (folder / ".ve/mcp.json").exists():
            return True
        time.sleep(0.2)
    return False


def check_mcp_allowed(env):
    """Agents get into an editor that a person opened only when that is switched on, and with its token."""
    folder = env.new_project("allowed é")
    vemcp = env.exe.with_name(env.exe.name.replace("veditor", "vemcp"))
    e = dict(os.environ, VEDITOR_SETTINGS_DIR=str(env.work / "settings-allowed"), VE_HEADLESS="1")
    link = folder / ".ve/mcp.json"
    editor = subprocess.Popen([str(env.exe), str(folder)], env=e, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=env.exe.parent)

    def until(what):
        for _ in range(600):
            try:
                if what(json.loads(link.read_text())):
                    return True
            except (OSError, ValueError):
                pass
            time.sleep(0.1)
        return False

    try:
        expect("the editor is open and lets nobody in", until(lambda j: not j.get("pipe") and not j.get("token")))
        with Client(vemcp, folder, e) as c:
            expect("the client is told how it is switched on", "--mcp on" in c.call("editor_status")["message"] and fails(c, "--mcp on", "scene_read") and fails(c, "--mcp on", "editor_start"))
            subprocess.run([str(env.exe), "--mcp", "on"], env=e, check=True, capture_output=True)
            expect("switched on while it runs", until(lambda j: j.get("pipe")) and c.call("wait", until="loaded")["open"])
            link.unlink()  # (as another editor of the project does when it closes)
            expect("agents find it again", until(lambda j: j.get("pipe")) and "message" not in c.call("scene_read"))
            pipe = json.loads(link.read_text())
            if os.name == "nt":
                with open("\\\\.\\pipe\\" + pipe["pipe"], "r+b", buffering=0) as stranger:
                    stranger.write(b'{"token": "' + b"0" * len(pipe["token"]) + b'"}\n')
                    try:
                        got = stranger.read(100)
                    except OSError:
                        got = b""
                expect("without the token the door shuts", got == b"")
            subprocess.run([str(env.exe), "--mcp", "off"], env=e, check=True, capture_output=True)
            expect("switched off", until(lambda j: not j.get("pipe")) and fails(c, "--mcp on", "scene_read"))
    finally:
        editor.kill()
        editor.wait()
    with Client(vemcp, folder, e) as c:
        expect("what a killed editor leaves doesn't count", link.exists() and "editor_start" in c.call("editor_status")["message"])
        expect("an agent starts one of its own", c.call("editor_start", headless=True)["started"])
        c.call("scene_edit", operations=[{"op": "create", "name": "Unsaved"}])
        c.call("asset_write", path="materials/kept.material", create=True)
        c.call("asset_write", path="materials/kept.material", values={"roughness": 0.123}, save=False)
    expect("it ends when the agent has gone", ends(folder, 60))
    with Client(vemcp, folder, e) as c:
        asked = c.call("editor_start", headless=True).get("dialog", {})
        expect("what it hadn't saved is offered the next time", "Restore" in asked.get("buttons", []), str(asked))
        c.call("dialog", press="Restore")
        c.call("wait", until="loaded")
        kept = c.call("asset_read", path="materials/kept.material")
        expect("and is there", c.call("scene_read", search="Unsaved")["found"] == 1 and kept["unsaved"] and abs(kept["values"]["roughness"] - 0.123) < 1e-6, str(kept))
        c.call("command_run", id="exit")
        c.call("dialog", press="Discard")
        expect("discarded, it ends", ends(folder))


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


CHECKS = {"edit": check_edit, "settings": check_settings, "hub": check_hub, "panels": check_panels, "effects": check_effects,
          "agents": check_agents, "mcp": check_mcp, "mcp_allowed": check_mcp_allowed}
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
        except (Failed, subprocess.TimeoutExpired, OSError, ValueError, ToolError) as e:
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
