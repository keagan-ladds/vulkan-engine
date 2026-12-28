# The title screen's scene

The main menu stands over a scene of its own, `scenes/menu_valley.json`: a man
with a rucksack and a rifle at his camp on a hilltop, looking down on the
homestead by the river as the sun sets. Smoke rises from the yard, egrets fly
to their roost, and the camera hardly moves.

See it: start the game, or, without a window,

```bash
VE_HEADLESS=1 SAVANNA_MENU=1 VE_CAPTURE=title.png VE_CAPTURE_FRAME=60 VE_BENCH=4,62 ./savanna
SAVANNA_SCENE=scenes/menu_valley.json ./savanna     # without the menu: walk about in it
```

## 1. How it is composed

`tools/blender/menu/layout.py` holds the whole composition as numbers. Things
are placed by where they stand in the picture: `seen(angle, distance)` turns
degrees right of the middle and metres from the camera into a position, so
"the house, 15 degrees to the right and 70 m away" is one line. The other tools
read this file; change it and run them again.

| In the picture | What it is |
|---|---|
| Left edge, near | The camp: a lean-to with a rusty roof and torn cloth (`camp.py`), a folding chair, the outpost's and Poly Haven's props, a lit lantern, a big thorn tree over it (`CAMP_TREE`) |
| Left of the middle | The man, 5.8 m away, seen from behind |
| Middle | The river from the horizon to the right edge, catching the sun; an inselberg behind it |
| Right | The homestead turned to the camera, its yard, fences, shed, the jeep, a column of smoke |
| Horizon | Five ranges in the haze (`ranges.gltf`, no collision) and the sun, low on the right |

The light and the grade (the GT7 tonemapper) are those of
`scenes/homestead_sunset.json`; only the hour and where the sun goes down
differ (`DayNight` `timeOfDay`, `sunPathYaw`), and the sky: the clouds are
frayed (`SceneLook` `cloudWisps`), moved (`CLOUDS` in `layout.py`) so that a
gap stands in front of the sun, and drawn back from its disc
(`sunClearing`, 3 degrees), which keeps it round while they drift. Another cloud
scale, coverage or hour closes the gap; look for a new offset with everything
but the sky left out of the scene, which takes seconds.

The tree over the camp is `models/savanna/camp_thorn.gltf`, drawn for this view
(`CAMP_LIMBS` and `CAMP_PADS` in `tools/blender/savanna/flora.py`): its trunk
stands behind the lean-to, the long arm reaches into the picture and one low
branch hangs over the roof. It is placed unturned; turn it and the arm points
elsewhere.

The hill's grass is real blades (`models/savanna/blades_*.gltf`, made by
`tools/blender/savanna/blades.py`) lit one by one (`GrassLayer::bladeLight`);
the plain beyond it keeps the cheaper dropseed cards.

The valley rolls (`SWELLS` in `layout.py`) and is dark with scrub: two layers of
`models/savanna/thicket.gltf`, one in groves (`clusterFrequency`), one of lone
clumps, and none on the hilltop (a `FoliageExclusion`). They cast shadows only
within 40 m (`shadowDistance`): the sun is behind them, and a clump that shades
itself turns black instead of letting the light through. Judge them with the
game's full shadows; a short shadow distance hides the fault. Behind them stand five
ranges (`RANGES`), each higher than the one before; what sets them apart is the
haze, which has to go on growing for 7.6 km (`SceneLook.fogDistance`) and reach
over their tops (`fogHeightFalloff` 0.004). `fogTint` makes it violet away from
the sun.

The camera looks into the sun, so everything it sees of the camp and the yard is
in shade. Three point lights without shadows stand in for what the land behind
the camera throws back (`LIGHTS` in `layout.py`): "Camp fill" beside the camera,
"Yard fill" high over the slope, and "Edge light" at the man's right shoulder,
which gives him the warm edge of the evening. Any one of them can be deleted
without harm to the rest.

## 2. How it is made

Everything is in `tools/blender/menu/`. The Blender tools need the `bpy`
module; run them in this order after a change:

| Tool | Makes |
|---|---|
| `land.py` | `terrain/menu_valley.png` (the hill, the valley, the river's bed), `models/menu/mountain.gltf` and `ranges.gltf` with their textures |
| `camp.py` | `models/menu/leanto.gltf`, `camp_chair.gltf`, the cloth, a bedroll, a coil of rope and a map |
| `man.py` | `models/menu/man.gltf`: see below |
| `scene.py` | `scenes/menu_valley.json`: takes the yard, the light and the grade out of the homestead scenes and places the rest. No Blender |

**The man** starts as a public-domain body (`human.py`: MakeHuman's base mesh,
shapes and skeleton). `man_body.py` poses it and lets shirt and trousers fall
on it as simulated cloth; `man.py` adds boots, belt, pouches, pockets, scarf,
cap and rucksack, bakes all of it on a light mesh (58,000 triangles, one 2048
set of textures)
and gives him a rifle and a 12-second loop of breathing and shifting weight
(four bones, clip "Idle"). He is made to be seen from behind at a few metres: his
shirt is open under the pack's straps and his face is plain.
The rucksack, its pockets and the pouches are bags of cloth filled by pressure and
pulled in where their straps sit (`stuffed`), and their flaps are sheets that
fall over them (`sheet`): change a size and they settle anew. `man.py --sculpt
file.blend` stops before the bake and saves the detailed figure to look at.
The clothes' simulation takes a few minutes and is kept in the folder
`$MENU_CACHE` (default `tools/blender/menu/cache`), as are the downloads.

## 3. How the menu uses it

`queueLevel` (main.cpp) loads this scene in place of the world while the title
is wanted (`titleWanted`). `MainMenu` finds the scene's object **"Menu view"**
and looks from there with a 36 degree lens, drifting a few centimetres; it
leaves the clock, the weather and the grade to the scene. "New game",
"Continue" and "Load" load the world behind the loading screen, "Join game"
loads it first and then connects, and "Main menu" in the pause menu comes back
(`loadTitle`). In a scene without a "Menu view" the title looks at the
savanna's camp at dusk, as before.

Test: `SAVANNA_AUTOTEST=menu` (docs/04-agent-handoff.md, "Testing").

## 4. Sources

- The body, its skeleton, shapes, base clothes and hair: MakeHuman's core
  assets (CC0), from the npm package `ara3d-data`.
- The rifle, rocks, crate, table, bottle, lantern and the fabric and
  leather scans: [Poly Haven](https://polyhaven.com) (CC0).
