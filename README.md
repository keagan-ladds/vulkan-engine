# vulkan-engine

A C++20 / Vulkan 1.3 game engine for 3D games with large outdoor worlds and
atmospheric lighting. It comes with a desktop editor, a terrain and world
builder, and a template for starting your own game.

The engine is pre-1.0. [docs/09-api-stability.md](docs/09-api-stability.md) says
which APIs are settled and which still change, and [CHANGELOG.md](CHANGELOG.md)
lists what changed.

## What it does

- **Rendering:** a render graph, PBR materials and custom GLSL shaders,
  cascaded and point-light shadows, GPU instancing with LODs and impostors,
  temporal anti-aliasing and HDR output. Hardware ray tracing and the DLSS,
  FSR and XeSS upscalers are optional.
- **Worlds:** streamed terrain, biomes, foliage, grass, rivers, lakes and roads.
- **Atmosphere** (an optional module): sky and volumetric clouds, fog, weather,
  water, particles, bloom and colour grading.
- **Gameplay:** game objects and components, physics (Jolt), animation with IK
  and ragdolls, navigation (Recast), audio, input, UI, save games and
  multiplayer.
- **Tools:** an editor with undo, prefabs and C++ code that reloads while it
  runs; a world builder with erosion; an asset cooker and game packaging.

## Repository layout

| Folder | What it is |
|---|---|
| `engine/` | `ve_engine`, the core library |
| `effects/` | `ve_effects`, the optional visual effects |
| `worldgen/` | the world builder: `ve_worldgen` and its command line, `veworld` |
| `editor/` | `ve_editor`, the scene editing that the editor program is built on |
| `veditor/` | `veditor`, the desktop editor, `vfxeditor`, the one for effects, and `veplayer`, which runs a game project |
| `testbed/` | the engine's tests, one feature at a time |
| `templates/game/` | a starting point for a new game |
| `tools/` | test runner, checks and asset scripts |
| `docs/` | guides, architecture, conventions and design decisions |

## Build

You need CMake 3.26 or later, a C++20 compiler, the Vulkan SDK (or your
distribution's Vulkan packages with `glslc`) and, to run anything, a Vulkan 1.3
GPU and driver. CMake downloads the other libraries when it configures. The
editor also needs Qt 6.5 or later; without Qt it is left out and the rest builds.

### Linux

```bash
sudo apt install build-essential cmake ninja-build libvulkan-dev glslc \
                 vulkan-validationlayers libsdl2-dev libglm-dev
cmake --preset debug              # or release, which builds into build-release/
cmake --build --preset debug
cd build/testbed && ./testbed     # pick an engine feature to look at
```

### Windows, Visual Studio

Install the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows), Git and
Visual Studio 2022 or later with the "Desktop development with C++" workload.
Then, in a Developer PowerShell:

```powershell
cmake --preset msvc                      # the newest Visual Studio; or vs2022, vs2026
cmake --build --preset msvc-release      # builds into build-vs\
.\build-vs\veditor\veditor.exe           # the editor: make or open a project
```

Qt is found by itself in `C:\Qt\<version>\msvc2022_64`; anywhere else, set
`CMAKE_PREFIX_PATH`.

### Windows, MinGW-w64

GCC works too, for example from [w64devkit](https://github.com/skeeto/w64devkit).
With its `bin` folder on `PATH` and the Vulkan SDK installed:

```powershell
cmake --preset debug -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++
cmake --build --preset debug
.\build\testbed\testbed.exe
```

A build folder can't switch generators: delete `build/` first if Visual Studio
configured it.

### VS Code

Press F5 to build and debug the editor or the testbed. The configurations are in
`.vscode/launch.json` and need the C/C++ extension.

## Make a game

Games live in their own folder or repository and don't change the engine. There
are two ways to start:

- **A project in the editor.** Choose New in `veditor`. A project is a folder of
  assets, shaders and C++ code that the editor builds and reloads for you.
  Projects with their own code need Windows and Visual Studio for now. See
  [docs/29-game-projects.md](docs/29-game-projects.md).
- **A program of your own**, on Linux or Windows, from the template:

  ```bash
  cp -r templates/game ~/my-game && cd ~/my-game
  cmake -S . -B build -G Ninja -DVE_ENGINE_DIR=/path/to/vulkan-engine
  cmake --build build && ./build/bin/mygame
  ```

[docs/10-getting-started.md](docs/10-getting-started.md) goes from nothing to a
running game on a prebuilt engine.

## Test

```bash
python3 tools/test.py             # what your change touches
python3 tools/test.py --all       # the whole testbed
python3 tools/test.py --tier 2    # the testbed and the editor, before a merge
```

`VE_HEADLESS=1` renders without showing a window. On a machine without a display,
put `xvfb-run -a` in front; without a GPU, Mesa's lavapipe
(`mesa-vulkan-drivers`) renders on the CPU.

## Documentation

[docs/README.md](docs/README.md) lists everything. Good places to start:

- [Getting started](docs/10-getting-started.md): your first game
- [Architecture](docs/01-architecture.md): how the engine is put together
- [Conventions and recipes](docs/03-conventions.md): how to add a component, material or render pass
- [Editor](docs/05-editor.md) and [worlds](docs/06-world.md)
- [Working on the engine](docs/04-agent-handoff.md): the work loop, checks and debugging tools
