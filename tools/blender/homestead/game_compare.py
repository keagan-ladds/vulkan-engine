"""Compare a sandbox frame of the hero view with the look-dev's frame as light, region by region.

Both frames are shown through the same table (``game_view.py``'s view LUT: the sandbox frame by
``SceneLook.viewLut``, the look-dev's by Blender, whose transform the table is). Undoing the table gives the
scene-linear colour at its input for every pixel of either frame: light times material, after exposure, before
the grade. A ratio of two such colours is a ratio of light, which a ratio of display values is not (the tone
curve is flat in the highlights and steep in the shadows)::

    python3 game_compare.py FRAME.png [--assets DIR] [--lookdev 08_final.jpg] [--map ratio.jpg]

prints, for each region of the hero frame (camera S1), the look-dev's and the frame's mean scene-linear colour,
their ratio per channel and the difference in stops of luminance. ``--map`` also writes a picture of that
difference over the whole frame (red: the sandbox frame is brighter, blue: darker, full colour at 1.5 stops).
A frame taken through another tone curve than the table cannot be compared this way, and the committed scenes use the
engine's own (Gran Turismo 7): take FRAME in a scene written by ``game_scene.py --lookdev-view --out FILE``.

Needs ``numpy`` and ``Pillow``; no Blender.
"""
import argparse
import os
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
LOOKDEV = os.path.normpath(os.path.join(HERE, "..", "..", "..", "docs", "screenshots", "homestead_lookdev", "08_final.jpg"))
VIEW_LUT = "textures/homestead/view_lookdev.png"
MIN_STOP, MAX_STOP = -12.5, 5.5         # the table's range: view_lut.py's
LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)
SIZE = (960, 540)                        # both frames are compared at this size

# Regions of the hero frame: x0, y0, x1, y1 in the pixels of a 1920 x 1080 frame.
REGIONS = {
    "yard, bottom strip": (580, 990, 1880, 1070), "yard, left": (0, 1000, 480, 1080), "yard, right": (1600, 900, 1920, 1080),
    "yard in shade": (30, 960, 300, 1010), "veld, near": (20, 700, 140, 780), "veld, middle": (250, 630, 440, 670),
    "wall, sunlit": (1010, 690, 1100, 800), "wall, sunlit, right": (1230, 640, 1290, 720),
    "wall in shade, top": (1075, 500, 1100, 560), "wall in shade, low": (1075, 600, 1100, 640), "wall in shade, left": (840, 504, 960, 624),
    "post, sunlit": (988, 600, 1004, 800), "deck floor": (1100, 815, 1300, 835), "deck's front edge": (780, 850, 1000, 890),
    "roof": (768, 240, 1080, 336), "gable in shade": (560, 250, 660, 330), "dish": (1350, 250, 1450, 330), "tank": (1580, 270, 1700, 330),
    "sky, upper right": (1380, 36, 1560, 108), "sky, low left": (240, 430, 340, 480), "sky on the horizon": (240, 520, 440, 570),
    "hills": (1656, 216, 1872, 336), "near tree's crown": (72, 72, 360, 192), "far tree's crown": (700, 60, 1000, 130),
    "papaya": (1760, 500, 1900, 580), "blue drum": (285, 840, 350, 900), "window pane": (972, 562, 988, 590),
}


class Table:
    """A view LUT as a function: scene-linear colour -> display colour (sRGB encoded, 0..1), and back."""

    def __init__(self, path):
        strip = np.asarray(Image.open(path).convert("RGB"), np.float32) / 255.0
        n = strip.shape[0]
        if strip.shape[1] != n * n:
            raise SystemExit("%s is not a strip of %d slices" % (path, n))
        self.n = n
        self.cells = strip.reshape(n, n, n, 3)           # [green, slice (blue), red]

    def show(self, colours):
        """Display colour of scene-linear ``colours`` (... x 3), read as color_grading.frag reads the strip."""
        n = self.n
        e = (np.log2(np.maximum(colours, 1e-10)) - MIN_STOP) / (MAX_STOP - MIN_STOP) * (n - 1)
        e = np.clip(e, 0, n - 1 - 1e-4)
        i = np.floor(e).astype(np.int32)
        t = (e - i).astype(np.float32)
        out = np.zeros(colours.shape, np.float32)
        for dr in (0, 1):
            for dg in (0, 1):
                for db in (0, 1):
                    w = ((t[..., 0] if dr else 1 - t[..., 0]) * (t[..., 1] if dg else 1 - t[..., 1])
                         * (t[..., 2] if db else 1 - t[..., 2]))
                    out += w[..., None] * self.cells[i[..., 1] + dg, i[..., 2] + db, i[..., 0] + dr]
        return out

    def undo(self, shown, rounds=40):
        """Scene-linear colour the table shows as ``shown``: each channel through the grey ramp first, then
        corrected by what the table makes of the guess. Colours the table cannot show come out as the nearest
        it finds (a pixel of a JPEG can be one)."""
        stops = np.linspace(MIN_STOP, MAX_STOP, 600)
        grey = (2.0 ** stops).astype(np.float32)
        ramp = self.show(np.stack([grey, grey, grey], -1))
        ramp = [np.maximum.accumulate(ramp[:, c] + np.arange(len(stops)) * 1e-9) for c in range(3)]

        def by_ramp(values):
            return np.stack([2.0 ** np.interp(values[..., c], ramp[c], stops) for c in range(3)], -1)

        target = by_ramp(shown)
        guess = target.copy()
        for _ in range(rounds):
            got = by_ramp(self.show(guess.astype(np.float32)))
            guess = np.clip(guess * (target / np.maximum(got, 1e-9)) ** 0.7, 2.0 ** MIN_STOP, 2.0 ** MAX_STOP)
        return guess.astype(np.float32)


def light(path, table):
    """The frame at ``path`` as scene-linear colours, SIZE[1] x SIZE[0] x 3."""
    shown = np.asarray(Image.open(path).convert("RGB").resize(SIZE, Image.LANCZOS), np.float32) / 255.0
    return table.undo(shown)


def region(frame, box):
    """Mean colour of a region (x0, y0, x1, y1 in 1920 x 1080 pixels) of a frame from ``light``."""
    sx, sy = frame.shape[1] / 1920.0, frame.shape[0] / 1080.0
    x0, y0, x1, y1 = box
    return frame[int(y0 * sy):int(y1 * sy), int(x0 * sx):int(x1 * sx)].reshape(-1, 3).mean(0)


def difference_map(lookdev, frame, path):
    """Write the difference in stops of luminance as a picture: red brighter, blue darker, white the same."""
    def blurred(values):
        small = Image.fromarray(values).resize((SIZE[0] // 4, SIZE[1] // 4), Image.BOX)
        return np.asarray(small.resize(SIZE, Image.BILINEAR))
    stops = np.log2(np.maximum(blurred(frame @ LUMA), 1e-4) / np.maximum(blurred(lookdev @ LUMA), 1e-4))
    t = np.clip(stops / 1.5, -1, 1)
    rgb = np.stack([np.where(t > 0, 1.0, 1.0 + t), 1.0 - np.abs(t), np.where(t < 0, 1.0, 1.0 - t)], -1)
    Image.fromarray((rgb * 255).astype(np.uint8)).save(path, quality=90)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("frame", help="the sandbox's frame of the hero view (camera S1), taken through the view LUT")
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder with " + VIEW_LUT)
    ap.add_argument("--lookdev", default=LOOKDEV, help="the look-dev's frame of the same view")
    ap.add_argument("--map", help="also write the difference over the whole frame to this picture")
    args = ap.parse_args(argv)

    table = Table(os.path.join(args.assets, VIEW_LUT))
    lookdev, frame = light(args.lookdev, table), light(args.frame, table)
    print("%-22s | look-dev             | frame                | frame / look-dev   | stops" % "region")
    for name, box in REGIONS.items():
        a, b = region(lookdev, box), region(frame, box)
        ratio = b / np.maximum(a, 1e-6)
        print("%-22s | %.3f %.3f %.3f    | %.3f %.3f %.3f    | %.2f %.2f %.2f     | %+.2f"
              % ((name,) + tuple(a) + tuple(b) + tuple(ratio) + (np.log2((b @ LUMA) / (a @ LUMA)),)))
    if args.map:
        difference_map(lookdev, frame, args.map)
        print("difference map:", args.map)
    return 0


if __name__ == "__main__":
    sys.exit(main())
