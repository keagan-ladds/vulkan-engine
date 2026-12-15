# The homestead look-dev (Blender)

An art target, not engine output: the rural homestead from the construction
kit's reference sheet, designed, modelled, textured and lit in Blender and
path-traced with Cycles. It exists to settle what the homestead should look
like before any of it is rebuilt as game assets. Nothing here is loaded by the
engine or the sandbox.

![final frame](screenshots/homestead_lookdev/08_final.jpg)

Everything is a script; no `.blend` file is committed. The scripts live in
`tools/blender/homestead/` and rebuild the whole scene from the blueprint and
the downloaded scans.

## From blockout to final frame

Every frame is rendered from the same camera with the same sun, so the frames
differ only in what has been detailed. Parts not yet detailed stay grey.

![all nine frames on one sheet](screenshots/homestead_lookdev/progress_sheet.jpg)

| Frame | What is detailed |
|---|---|
| ![](screenshots/homestead_lookdev/01a_blockout_first_pass.jpg) | **01a** First-pass grey blockout, straight from the blueprint |
| ![](screenshots/homestead_lookdev/01b_blockout.jpg) | **01b** Blockout after checking it against the reference (dish, tank, tree shapes) |
| ![](screenshots/homestead_lookdev/02_timber.jpg) | **02** Timber: posts, beams, rafters, gable boards, deck, railings, stairs, stumps |
| ![](screenshots/homestead_lookdev/03_roof.jpg) | **03** Corrugated roof: lapped sheets, ridge and hip caps, nails |
| ![](screenshots/homestead_lookdev/04_walls.jpg) | **04** Walls: mud brick under a flaking earth render, stone plinth, lintels |
| ![](screenshots/homestead_lookdev/05_openings.jpg) | **05** Door, windows, glass, curtains |
| ![](screenshots/homestead_lookdev/06_props.jpg) | **06** Props: tank tower, dish, drums, furniture, posters, clutter |
| ![](screenshots/homestead_lookdev/07_environment.jpg) | **07** Environment: ground, grass, trees, hill range, sky |
| ![](screenshots/homestead_lookdev/08_final.jpg) | **08** Final grade |

## Other views of the finished scene

The blueprint fixes six more cameras. They are rendered from the finished,
graded scene and show what the hero frame cannot: the surfaces up close and
the sides that face away from it.

| View | Camera |
|---|---|
| ![](screenshots/homestead_lookdev/view_s3_walkup.jpg) | **S3** Walk-up, eye height at the foot of the steps |
| ![](screenshots/homestead_lookdev/view_s4a_wall.jpg) | **S4a** West wall close-up: earth render flaking off the scratch coat and the mud brick |
| ![](screenshots/homestead_lookdev/view_s4c_roof.jpg) | **S4c** Roof: lapped sheets in their five states of rust, ridge and hip caps |
| ![](screenshots/homestead_lookdev/view_s2_west.jpg) | **S2** West three-quarter: tank tower, pawpaw, gable end |
| ![](screenshots/homestead_lookdev/view_s4b_ground.jpg) | **S4b** Ground contact: stone plinth, soil, grass |
| ![](screenshots/homestead_lookdev/view_s5_back.jpg) | **S5** Back three-quarter, the shaded side |

## What is in `tools/blender/homestead/`

| File | What it is |
|---|---|
| `ART_DIRECTION.md` | The art bible: reading of the reference, blueprint, material and weathering rules per surface, set dressing, light and cameras, and the checklist a frame is judged against. Where it disagrees with `layout.py`, `layout.py` wins (see its Amendments section). |
| `layout.py` | Single source of truth for every dimension and position, in metres on the 2 m grid: walls and openings, every timber member, roof planes and sheets, deck, railings, stairs, tank tower, props, trees, sun, cameras. `python3 layout.py` runs its self-check; `--plot DIR` draws plan and elevations. |
| `assets.json`, `assets.lock.json`, `fetch_assets.py`, `verify_assets.py` | The Poly Haven (CC0) scans the scene uses, pinned by md5, and the scripts that download and check them. |
| `common.py`, `PIPELINE_NOTES.md` | The shared Cycles library (render setup, HDRI world, layered PBR materials with true displacement, masks, scatter, cameras, compositor) and its manual, including what does not work in Blender 5.3. |
| `blockout.py` | Grey proxies of all six parts, built from `layout.py`, plus the fixed hero camera and light. |
| `timber.py`, `roof.py`, `walls.py`, `openings.py`, `props.py`, `environment.py` | One detail module per part, each exposing `build(scene=None)`. `environment.py` also supplies the sky, the weak interior fill and the final grade. |
| `scene.py` | Assembles the scene from detail modules and proxies and renders any camera or progress frame. |
| `publish.py` | Copies the rendered frames into `docs/screenshots/homestead_lookdev/` as JPEGs and builds the sheet of all progress frames. Needs Pillow only. |

## Rebuilding it

Needs Python 3.13 with `bpy` 5.3 (`pip install bpy`), `numpy` and `Pillow`.
Cycles runs on the CPU; the numbers below are from 4 cores and 15 GB of memory.

```bash
cd tools/blender/homestead
python3 fetch_assets.py --alternates          # about 3.6 GB into .cache/polyhaven/ (git-ignored)
python3 verify_assets.py --require-all        # every asset opens and measures as recorded
python3 layout.py                             # blueprint self-check
python3 blockout.py --hero-only               # grey blockout from the hero camera
HOMESTEAD_THREADS=4 python3 scene.py --stage all        # every progress frame, 1920x1080
HOMESTEAD_THREADS=4 python3 scene.py --detailed structure,roof,walls,openings,props,environment \
    --camera S3 --res 960x540 --samples 48 --post --out /tmp/walkup.png
HOMESTEAD_THREADS=4 python3 scene.py --detailed structure,roof,walls,openings,props,environment \
    --camera S2,S4a,S4b,S4c,S5 --res 1280x720 --samples 96 --quality final --post \
    --out '.cache/out/views/{camera}.png'     # several cameras from one build
python3 publish.py                            # JPEGs and the progress sheet into docs/screenshots/
```

Output goes to `.cache/out/` unless `HOMESTEAD_OUT` names another folder.
Cameras are `S1` (hero), `S2`, `S3` (walk-up), `S4a`, `S4b`, `S4c` (close-ups)
and `S5` (back). A half-size preview of the full scene takes about 2 minutes to
build and 3 to render; a full-size frame at 128 samples about half an hour.

## What it is not

- **Not game-ready.** Walls and ground use render-time displacement, the roof
  alone is 738,000 polygons, and trees carry real leaf geometry. Bringing the
  homestead into the engine means baking these to the kit's pieces: low-poly
  meshes with normal and roughness maps, three levels of detail, colliders.
- **Not the engine's renderer.** Path-traced light, bounce and haze will not
  look the same in the rasteriser; treat the frames as the target to approach.
- **Hand-built where Poly Haven has nothing:** the umbrella thorns, dish, tank
  and tower, drums, bicycle, corrugated sheets, doors and windows, posters
  (invented content) and the mud brickwork.

The reference sheet itself is not in the repository.
