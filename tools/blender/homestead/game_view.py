"""Write the look-dev's colours as the engine's view LUT: ``textures/homestead/view_lookdev.png``.

The table is everything the look-dev does to a pixel's colour after its lens: the compositor's grade
(``environment.setup_post``: saturation, the warm lift of the shadows, gain) and Blender's display transform
(``common.setup_color``: the project's white balance, AgX with its look). With it as the scene's
``SceneLook.viewLut`` (``game_scene.py`` sets it) the sandbox shows a scene-linear colour as the look-dev's
render does, so what is left to match between the two is light and material, not the colour pipeline. The
scene's own grade stays neutral (contrast 1, saturation 1, no white balance); its exposure is the scene's.

    python3 game_view.py [--assets DIR] [--size 48]

Needs the ``bpy`` module, as ``../view_lut.py`` does (it writes the table).
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
for folder in (HERE, os.path.dirname(HERE)):
    if folder not in sys.path:
        sys.path.insert(0, folder)

SOURCE_ASSETS = os.path.normpath(os.path.join(HERE, "..", "..", "..", "sandbox", "assets"))
VIEW_LUT = "textures/homestead/view_lookdev.png"    # asset path: game_scene.py's LOOK names it
# Exposure of the hero frame's view: the HDRI's metered -1.12 EV plus common.EXPOSURE_BIAS_EV. Only the grade's
# shadow lift depends on it (the lift's knee is a level of the render before this exposure).
VIEW_EXPOSURE_EV = -0.12


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--assets", default=SOURCE_ASSETS, help="assets folder; the table goes into its textures/homestead")
    ap.add_argument("--size", type=int, default=48, help="texels per axis (default 48: a 2304 x 48 image)")
    args = ap.parse_args(argv)

    import bpy
    import common as hs
    import environment as env
    import view_lut

    # The look-dev's own colour management, read back from a scene it has set up: the table follows setup_color.
    scene = bpy.context.scene
    view, look = hs.setup_color(scene, exposure=0.0, white_balance_k=hs.WHITE_BALANCE_K)
    settings = scene.view_settings
    kelvin, tint = settings.white_balance_temperature, settings.white_balance_tint
    path = os.path.join(args.assets, VIEW_LUT)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    width, height = view_lut.write(path, args.size, view, look, kelvin, tint,
                                   grade=lambda colours: env.grade_colours(colours, VIEW_EXPOSURE_EV))
    print("%s: %d x %d, %s / %s, white balance %g K tint %g, grade: saturation %g, gain %s" % (
        path, width, height, view, look, kelvin, tint, env.GRADE_SATURATION, env.GRADE_GAIN))
    return 0


if __name__ == "__main__":
    sys.exit(main())
