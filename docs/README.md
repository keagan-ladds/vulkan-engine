# Planning & Design Docs

This folder holds everything needed to understand, build and continue the
engine. It is written so a person **or an AI coding agent** can pick up the
project cold and keep going.

| File | Purpose |
|---|---|
| [00-vision.md](00-vision.md) | What we're building and why: goals, non-goals, target aesthetic |
| [01-architecture.md](01-architecture.md) | How the engine is structured: modules, frame flow, GPU data model, render graph |
| [02-roadmap.md](02-roadmap.md) | Phased plan with checklists and acceptance criteria (**the source of truth for progress**) |
| [03-conventions.md](03-conventions.md) | Coding conventions + "how do I..." recipes (add a pass, material, component, asset) |
| [04-agent-handoff.md](04-agent-handoff.md) | Instructions for an agent executing the roadmap: workflow, verification, gotchas |
| [05-editor.md](05-editor.md) | The in-engine editor: reflection, inspector, undo, prefabs, how it's split |
| [06-world.md](06-world.md) | Big worlds: terrain streaming, biomes, foliage, grass |
| [07-audio.md](07-audio.md) | Audio: buses, 3D sources, zones, music, ambience |
| [08-world-streaming.md](08-world-streaming.md) | **Proposal:** cooking the procedural world per sector (terrain, environmental maps, foliage, grass, nav) and streaming it with placed objects (not built yet) |
| [09-api-stability.md](09-api-stability.md) | What game code can rely on: stable vs evolving APIs, versions, deprecations ([CHANGELOG](../CHANGELOG.md)) |
| [10-getting-started.md](10-getting-started.md) | **Start a game on the prebuilt engine**: get a package, new project, first code, editor, shipping |
| [11-rivers.md](11-rivers.md) | **Proposal:** spline rivers, lakes and swamps: carving, painting, flowing surface, streaming / far looks, water interaction (phases 1-6 built: carving, the water query, painting, the surface near and far, editor tools, interaction: disturbers, ripples and foam, buoyancy) |
| [14-construction-kit.md](14-construction-kit.md) | The construction kit: modular building pieces on a 2 m grid, the masonry shader, the homestead built from them |
| [15-homestead-lookdev.md](15-homestead-lookdev.md) | The homestead look-dev: the art target built and path-traced in Blender, frame by frame from blockout to final (not engine output) |
| [16-homestead-in-engine.md](16-homestead-in-engine.md) | **In progress:** the look-dev homestead as game assets and a sandbox scene: how the bakes are made, the light, stage-by-stage frames beside the Blender target |
| [17-militia-outpost.md](17-militia-outpost.md) | The militia outpost: an original checkpoint, compound, perimeter and patrol vehicle built in Blender, and the sandbox scene made from it with the homestead's pipeline (no engine changes) |
| [19-npc-architecture.md](19-npc-architecture.md) | **Design:** NPCs: factions, perception and memory, foot and vehicle movement behind one interface, goal-scoring brains, squads, routes, sites, off-screen simulation, and the build order |
| [20-jungle-foliage.md](20-jungle-foliage.md) | Jungle foliage: twelve rainforest plants built in Blender with three levels of detail and painted wind weights, and the sandbox scene that grows them |
| [21-savanna-foliage.md](21-savanna-foliage.md) | savanna foliage: which savanna, its structure, the trees, shrubs and grasses a savanna biome needs, how each would be built, budgets, build order, and what was built (22 plants, 7 grasses, rocks, the sandbox scene and its grade) |
| [22-desert-foliage.md](22-desert-foliage.md) | **Research and build:** desert foliage: which desert (the Namib and its Karoo margin), its zones, the trees, shrubs, grasses, ground and rocks a desert biome needs, how each would be built, budgets and build order; stage 1 built: a Sossusvlei-like dune sea with star dunes, slip faces at the angle of repose, rippled sand, a white clay pan with dead trees, a granite inselberg and an evening grade |
| [23-swamp-foliage.md](23-swamp-foliage.md) | **Research and build:** swamp foliage: which swamp (the Okavango Delta), its zones by water depth, the water plants, palms and trees a swamp biome needs, how each is built, budgets, and what was built (7 water grasses, 7 plants, a delta heightmap and the sandbox scene `scenes/swamp_foliage.json`) |
| [24-reflection-probes.md](24-reflection-probes.md) | Reflection probes: what reflects (ray tracing, screen space, probes, the sky map, `AmbientProbe`), `ReflectionProbe` boxes that capture the room once and are re-lit for the time of day (**phase 1 is built**: section 10 says how to use it and its limits), and the design of what follows: lamps and ray shadows in the relight, cook and streaming, a live probe at the camera for the open world, diffuse light, HDRIs |
| [25-village-kit.md](25-village-kit.md) | The village kit: buildings that share tiling textures and a trim sheet, varied by vertex paint; the Dusty Heron bar scene; how to rebuild and extend them |
| [26-wildlife.md](26-wildlife.md) | Shoals and flocks (`Flock`): fish that follow a river, birds that fly over; how they are simulated and drawn, how to make an animal, the tigerfish and the cattle egret |
| [27-menu-scene.md](27-menu-scene.md) | The title screen's scene: a man at his camp on a hill above the homestead at sunset; how it is composed and built, and how the menu uses it |
| [28-world-builder.md](28-world-builder.md) | The world builder: `veworld` turns described terrain features and biomes into an eroded 8 km heightmap and a biome map (built), drawn in the editor's World Builder window; an optional first draft of rivers and roads; detailed erosion (planned) |
| [29-game-projects.md](29-game-projects.md) | Game projects and the standalone editor (`veditor`): a game as a folder of assets and code, C++ code reloaded while the editor runs, what is and isn't contained when it crashes, debugging, and packaging one optimised program |
| [30-ai-agents.md](30-ai-agents.md) | AI agents in the editor: setting up the MCP server (`vemcp`) for Claude Code and others, what it allows, its tools, how a new feature becomes reachable |
| [13-showcase.md](13-showcase.md) | The showcase scene: a savanna waystation dressed with CC0 photoscans, how its assets are processed and regenerated |
| [12-outpost-kit.md](12-outpost-kit.md) | The sandbox's outpost kit: Blender-made buildings and props with three levels of detail, how they're generated, the test scene |
| [18-perf-tests.md](18-perf-tests.md) | Performance tests that need a real GPU (standard shader variants: translucency, discard / early-Z), with scripts in `tools/perf` |
| [decisions.md](decisions.md) | Architecture decision log: what was chosen, alternatives, and why |

## Quick start

The demo game, Savanna, is the project in `sandbox/`: open it with the editor
(`build-vs/veditor/veditor.exe sandbox`, [29-game-projects.md](29-game-projects.md)).

```bash
cmake -S . -B build -G Ninja        # Debug, validation layers on
cmake --build build
cd build/testbed && ./testbed       # one engine feature at a time (testbed/README.md)
```

Controls are listed in the sandbox README section of [00-vision.md](00-vision.md#test-scene-savanna).

## Reference screenshots

`screenshots/` shows what the test scene should look like (Iris Xe, 1600×900).
Use them to spot visual regressions:

| | |
|---|---|
| ![camp](screenshots/camp-sunset-overlay.jpg) Camp at sunset, F1 overlay with per-pass GPU timings | ![kopje](screenshots/kopje-dusk.jpg) Kopje at dusk: CSM shadows, low-poly boulders |
| ![night](screenshots/camp-night.jpg) Night: campfire/torch point-light shadows, smoke | ![rain](screenshots/camp-rain.jpg) Rain: wet ground, overcast sky, rain streaks |
| ![swamp](screenshots/swamp-sunset.jpg) Swamp: water shader, fog glow towards the sun | ![savannah](screenshots/savannah-dusk.jpg) Acacias and baobabs |
