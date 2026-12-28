"""Write Blender's display transform as a view LUT for the engine's colour grading.

    python3 tools/blender/view_lut.py --out sandbox/assets/textures/view_agx_mhc.png
    python3 tools/blender/view_lut.py --view AgX --look "AgX - Punchy" --white-balance 5600 --out ...

With the LUT as ``vfx::ColorGradingSettings::viewLut`` (tonemapper ``ViewLut``; in a sandbox scene
``SceneLook.viewLut``) the engine shows a scene-linear colour exactly as Blender's viewport and renders do with
that view transform and look: an asset looks the same in both, and a frame of the engine can be judged against a
Blender render light for light. Exposure is not part of the table (set it in the engine; Blender's is
``Scene.view_settings.exposure``); white balance is, if asked for. A script can fold a grade of its own into the
table as well: ``write(path, grade=...)`` (``homestead/game_view.py`` does, with its compositor's).

The image is a strip of ``--size`` slices of size x size texels. Red runs along a slice, green down it and blue
picks the slice, each axis the log2 of the scene-linear value from MIN_STOP to MAX_STOP (the range color_grading.frag
reads it with); a texel holds the display colour, sRGB encoded. A ``.texture`` file beside it tells the engine to
load it as data: no mip maps, no compression, clamped.

Needs the ``bpy`` module (Blender 4.2 or later for white balance), ``numpy`` and ``Pillow``.
"""
import argparse
import json
import os
import sys
import tempfile

import numpy as np

MIN_STOP = -12.5    # log2 of the darkest scene-linear value in the table (VIEW_LUT_MIN_STOP in color_grading.frag)
MAX_STOP = 5.5      # ... and of the brightest: 45 times diffuse white, past the white point of AgX and Filmic (16.3)
TEXTURE_SETTINGS = {"type": "Data", "mipmaps": False, "compress": False, "filter": "Linear", "wrap": "Clamp"}


def grid(size):
    """The table's input colours, scene-linear: ``size ** 3`` rows of RGB in the order of the strip's texels."""
    axis = 2.0 ** np.linspace(MIN_STOP, MAX_STOP, size)
    blue, green, red = np.meshgrid(axis, axis, axis, indexing="ij")     # slice, row, column
    # the strip is `size` rows of `size * size` texels: row = green, column = slice * size + red
    return np.stack([red, green, blue], -1).transpose(1, 0, 2, 3).reshape(-1, 3).astype(np.float32)


def display(colours, width, view, look, white_balance=None, tint=None):
    """What Blender shows for scene-linear ``colours`` (N x 3): N x 3 display values, 0..1, sRGB encoded."""
    import bpy

    height = len(colours) // width
    assert width * height == len(colours)
    image = bpy.data.images.new("ve_view_lut", width, height, float_buffer=True, is_data=False)
    image.colorspace_settings.name = "Linear Rec.709"
    pixels = np.ones((len(colours), 4), np.float32)
    pixels[:, :3] = colours
    image.pixels.foreach_set(pixels.ravel())
    scene = bpy.context.scene
    scene.display_settings.display_device = "sRGB"
    settings = scene.view_settings
    settings.view_transform = view
    settings.look = look
    settings.exposure = 0.0
    settings.gamma = 1.0
    if hasattr(settings, "use_white_balance"):
        settings.use_white_balance = white_balance is not None
        if white_balance is not None:
            settings.white_balance_temperature = float(white_balance)
            settings.white_balance_tint = float(tint or 0.0)
    elif white_balance is not None:
        raise SystemExit("this Blender has no white balance in its view settings (4.2 or later has)")
    scene.render.image_settings.file_format = "PNG"
    scene.render.image_settings.color_mode = "RGB"
    scene.render.image_settings.color_depth = "16"
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "view.png")
        image.save_render(path, scene=scene)
        shown = bpy.data.images.load(path)
        shown.colorspace_settings.name = "Non-Color"
        values = np.empty(len(colours) * 4, np.float32)
        shown.pixels.foreach_get(values)
        bpy.data.images.remove(shown)
    bpy.data.images.remove(image)
    # Blender's image rows run bottom to top, as does the image written and read back: row order is kept.
    return values.reshape(-1, 4)[:, :3]


def write(path, size=48, view="AgX", look="AgX - Medium High Contrast", white_balance=None, tint=None, grade=None):
    """Write the view LUT ``path`` (a PNG) and the ``.texture`` file beside it; returns the image's (width, height).

    Args:
        size: texels per axis: the image is ``size * size`` by ``size``.
        view, look: Blender's view transform and its look (``"None"`` for no look).
        white_balance, tint: the white point to adapt from in kelvin (``Scene.view_settings.white_balance_temperature``)
            and its tint, or ``None`` for no white balance.
        grade: a function of scene-linear colours (an N x 3 array, returns one) applied before the display
            transform, or ``None``: a grade that is done in scene-linear, such as a compositor's, becomes part of
            the table. The table's input is then the colour before that grade.
    """
    from PIL import Image

    colours = grid(size)
    if grade is not None:
        colours = np.asarray(grade(colours), np.float32).reshape(-1, 3)
    shown = display(colours, size * size, view, look, white_balance, tint)
    strip = np.clip(shown.reshape(size, size * size, 3) * 255.0 + 0.5, 0, 255).astype(np.uint8)
    Image.fromarray(strip).save(path)
    with open(path + ".texture", "w") as f:
        json.dump(TEXTURE_SETTINGS, f, indent=2)
        f.write("\n")
    return size * size, size


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--out", required=True, help="the PNG to write (a .texture file is written beside it)")
    parser.add_argument("--view", default="AgX", help="view transform (default AgX)")
    parser.add_argument("--look", default="AgX - Medium High Contrast", help='look of that view, or "None"')
    parser.add_argument("--white-balance", type=float, default=None, metavar="KELVIN",
                        help="white point to adapt from, as Scene.view_settings.white_balance_temperature (default: none)")
    parser.add_argument("--white-balance-tint", type=float, default=0.0, help="... and its tint")
    parser.add_argument("--size", type=int, default=48, help="texels per axis (default 48: a 2304 x 48 image)")
    args = parser.parse_args()

    width, height = write(args.out, args.size, args.view, args.look, args.white_balance, args.white_balance_tint)
    print("%s: %d x %d, %s / %s%s, scene-linear 2^%g .. 2^%g" % (
        args.out, width, height, args.view, args.look,
        "" if args.white_balance is None else ", white balance %g K tint %g" % (args.white_balance, args.white_balance_tint),
        MIN_STOP, MAX_STOP))


if __name__ == "__main__":
    sys.exit(main())
