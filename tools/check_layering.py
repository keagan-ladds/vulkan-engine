#!/usr/bin/env python3
"""Checks the engine's module layering (docs/01-architecture.md section 2).

The world builder's library (worldgen/, docs/28-world-builder.md) may use only
core, gfx and render, and nothing in the engine, the effects or the sandbox may use it.
The editor (editor/) is a library of its own on top of everything: it may use any
module, and neither the engine, the effects nor the player may use it.

The world builder's editor window (worldgen/editor/) sits on top of everything, like a game: the
engine and the effects may not use it; veditor adds it to the editor.

Scans every file under engine/src/ve/<module>/ for `#include "ve/<other>/..."`
(or <ve/<other>/...>) and reports includes of a module that <module> may not
depend on. Exit code 1 if there are any.

    python3 tools/check_layering.py

The rule: core <- gfx <- render <- scene; the feature modules (physics, anim,
gameplay, nav, net, world) build on the scene; assets, audio, ui and debug sit
on top, and app (the composition root that creates and wires every module) sits
above it all. A module never reaches
sideways or upwards, except for the known exceptions listed below (each with
its reason). Also: Jolt stays private to the physics module (D13).
"""

import pathlib
import re
import sys

# Each module's allowed dependencies (besides itself). Keep this in step with
# docs/01-architecture.md; a new module must be added here.
ALLOWED = {
    "core": set(),
    "gfx": {"core"},
    "render": {"core", "gfx"},
    "scene": {"core", "gfx", "render"},
    "physics": {"core", "render", "scene"},
    "anim": {"core", "render", "scene", "physics"},
    "gameplay": {"core", "render", "scene", "physics"},
    "net": {"core", "scene", "physics", "anim"},  # (bodies follow replicated poses; NetworkAnimator)
    "world": {"core", "gfx", "render", "scene", "assets", "physics"},
    "nav": {"core", "render", "scene", "physics", "world"},
    "assets": {"core", "gfx", "render", "scene", "anim", "physics", "audio"},
    "audio": {"core", "scene", "assets", "physics"},
    "debug": {"core", "gfx", "render", "scene", "physics", "nav"},
    "ui": {"core", "gfx", "render", "scene", "assets", "audio", "physics", "debug"},
    "app": "*",  # the composition root (Engine.cpp): creates and wires every module
}

# Files that aren't part of any module's layering.
EXEMPT = {
    "ve.hpp",  # the umbrella header games include
}

# Known exceptions: (file relative to engine/src/ve, module it may include).
EXCEPTIONS = {
    # The Engine header (the service locator every module may include) holds
    # EngineConfig, whose renderer options are plain data; no GPU types.
    ("core/Engine.hpp", "render"),
    # The renderer reads scene components (MeshRenderer, lights, Camera) as
    # plain data each frame; the doc's "the renderer reads the scene".
    ("render/SceneGatherer.cpp", "scene"),
    # ModelInstance loads a model by path and sets its Animator's clip.
    ("scene/MeshComponents.cpp", "assets"),
    ("scene/MeshComponents.cpp", "anim"),
    # DecalProjector loads its textures by path.
    ("scene/Decal.cpp", "assets"),
    # Prefab / scene files resolve asset paths through the AssetManager.
    ("scene/Prefab.cpp", "assets"),
    ("scene/SceneSerializer.cpp", "assets"),
    # Save games record and restore dynamic Rigidbodies.
    ("scene/SaveGame.cpp", "physics"),
    # ve::debug drawing (collider and navmesh debug lines); in turn
    # debug::drawEngineChannels draws them (a .cpp-level cycle only).
    # (Physics: only its debug-drawing file.)
    ("physics/PhysicsDebug.cpp", "debug"),
    ("nav/Navigation.cpp", "debug"),
    # Ambient layers weigh themselves by the terrain biomes / foliage around the listener.
    ("audio/Ambience.cpp", "world"),
    # Foliage: building-piece ghosts don't clear foliage (PlacementGhost).
    ("world/Vegetation.cpp", "gameplay"),
    # Its F1-overlay panel only shows while the overlay is open (UiLayer::debugOverlay).
    ("world/Foliage.cpp", "ui"),
    # Likewise the terrain's F1 "World maps" window (a picture of an environmental map).
    ("world/Terrain.cpp", "ui"),
}

# The world builder's library sits beside the engine: what it may include, and who may not include it.
WORLDGEN_ALLOWED = {"worldgen", "core", "gfx", "render"}
NOT_WORLDGEN = ["engine", "effects", "editor", "sandbox", "veditor"]
NOT_WORLDBUILDER = {"worldgen/src", "engine", "effects", "editor"} # its part in the editor (ve/worldbuilder)
# The editor: only programs for making games have it.
NOT_EDITOR = {"worldgen/src", "engine", "effects", "templates", "veditor/player", "veditor/vfx"}

INCLUDE = re.compile(r'^\s*#\s*include\s*[<"]ve/([A-Za-z_]+)/')
# Jolt (and the physics module's internal header) only in ve/physics/*.cpp.
JOLT = re.compile(r'^\s*#\s*include\s*[<"](Jolt/|ve/physics/JoltInternal\.hpp|JoltInternal\.hpp)')


def main() -> int:
    root = pathlib.Path(__file__).resolve().parent.parent / "engine" / "src" / "ve"
    violations, used = [], set()
    for path in sorted(root.rglob("*")):
        if path.suffix not in (".hpp", ".cpp", ".h", ".inl") or not path.is_file():
            continue
        rel = path.relative_to(root).as_posix()
        if rel in EXEMPT:
            continue
        module = rel.split("/")[0]
        if module not in ALLOWED:
            violations.append(f"{rel}: module '{module}' is not in ALLOWED (add it to tools/check_layering.py)")
            continue
        allowed = ALLOWED[module]
        for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if JOLT.match(line) and not (module == "physics" and (path.suffix == ".cpp" or path.name == "JoltInternal.hpp")):
                violations.append(f"{rel}:{n}: Jolt outside ve/physics/*.cpp: {line.strip()}")
                continue
            m = INCLUDE.match(line)
            if not m:
                continue
            other = m.group(1)
            if other == module or allowed == "*" or other in allowed:
                continue
            if (rel, other) in EXCEPTIONS:
                used.add((rel, other))
                continue
            violations.append(f"{rel}:{n}: {module} -> {other}: {line.strip()}")
    repo = root.parent.parent.parent
    for folder in ["worldgen/src", *NOT_WORLDGEN, "templates", "veditor/player", "veditor/vfx"]:
        for path in sorted((repo / folder).rglob("*")):
            if path.suffix not in (".hpp", ".cpp", ".h", ".inl") or not path.is_file():
                continue
            for n, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                m = INCLUDE.match(line)
                if not m:
                    continue
                bad = m.group(1) not in WORLDGEN_ALLOWED if folder == "worldgen/src" else m.group(1) == "worldgen"
                if folder in NOT_WORLDBUILDER and m.group(1) == "worldbuilder":
                    bad = True
                if folder in NOT_EDITOR and m.group(1) == "editor":
                    bad = True
                if bad:
                    violations.append(f"{path.relative_to(repo).as_posix()}:{n}: may not include this: {line.strip()}")
    for rel, other in sorted(EXCEPTIONS - used):
        print(f"note: exception no longer needed: ({rel!r}, {other!r})")
    for v in violations:
        print(v)
    if violations:
        print(f"{len(violations)} layering violation(s)")
        return 1
    print("layering OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
