"""light_split.py <out folder> [samples]: what lights the look-dev's hero frame.

Renders the frame twice at 640 x 360, lit by the sun lamp alone and by the world (the HDRI) alone, as scene-linear
EXR (sun.exr, sky.exr, and the same as sun.npy, sky.npy), and prints the mean colour of game_compare.py's regions in
each, at the look-dev's exposure: what a region in the shade has from the sun's bounces and what from the sky. The
two add up to the frame. Needs the asset cache (fetch_assets.py); 64 samples take about 8 minutes.

    python3 tools/blender/homestead/light_split.py /tmp/split
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bpy                      # noqa: E402
import numpy as np              # noqa: E402
import scene as SC              # noqa: E402
import common as hs             # noqa: E402
import blockout as bo           # noqa: E402
import game_compare as GC       # noqa: E402

if len(sys.argv) < 2:
    sys.exit(__doc__)
out = sys.argv[1]
samples = int(sys.argv[2]) if len(sys.argv) > 2 else 64
os.makedirs(out, exist_ok=True)
parts = ("structure", "roof", "walls", "openings", "props", "environment")
t0 = time.time()
SC.build_scene(parts)
print("built in %.0f s" % (time.time() - t0), flush=True)
scene = bpy.context.scene
bo._remove_rig(scene)
hs.setup_cycles(scene, "preview", samples=samples, resolution=(640, 360))
hs.clear_post(scene)
env = SC.detail_module("environment")
light = env.setup_lighting(scene)
cam = bo.add_layout_camera("S1", scene)
world, sun = light["world"], light["sun"]
print("exposure %.3f EV; sun lamp %s" % (light["exposure"], sun.name if sun else None), flush=True)

def frame(name, sun_on, world_on):
    if sun is not None:
        sun.hide_render = not sun_on
    for flag in ("diffuse", "glossy", "transmission", "scatter"):
        setattr(world.cycles_visibility, flag, world_on)
    t = time.time()
    hs.render(scene, os.path.join(out, name + ".png"), camera=cam, exr_path=os.path.join(out, name + ".exr"))
    print("%s: %.0f s" % (name, time.time() - t), flush=True)
    img = bpy.data.images.load(os.path.join(out, name + ".exr"))
    w, h = img.size
    px = np.empty(w * h * 4, np.float32)
    img.pixels.foreach_get(px)
    bpy.data.images.remove(img)
    return px.reshape(h, w, 4)[::-1, :, :3]          # top row first

res = {"sun": frame("sun", True, False), "sky": frame("sky", False, True)}
np.save(os.path.join(out, "sun.npy"), res["sun"])
np.save(os.path.join(out, "sky.npy"), res["sky"])
k = 2.0 ** light["exposure"]
print("region                 | sun's light (direct and bounced) | the world's light          | the world's share R G B")
for name, (x0, y0, x1, y1) in GC.REGIONS.items():
    s = [res[v][int(y0 / 3):max(int(y1 / 3), int(y0 / 3) + 1), int(x0 / 3):max(int(x1 / 3), int(x0 / 3) + 1)].reshape(-1, 3).mean(axis=0) * k for v in ("sun", "sky")]
    share = s[1] / np.maximum(s[0] + s[1], 1e-9)
    print("%-22s | %.4f %.4f %.4f           | %.4f %.4f %.4f     | %.2f %.2f %.2f" % (name, *s[0], *s[1], *share))
print("total %.0f s" % (time.time() - t0))
