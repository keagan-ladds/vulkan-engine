"""Copy the rendered frames into the docs as JPEGs and build the progress contact sheet.

Reads the PNGs that scene.py and blockout.py wrote under ``$HOMESTEAD_OUT`` (default
``.cache/out`` next to this file)::

    progress/NN_slug.png     the progress frames (hero camera)
    views/<camera>.png       the other cameras of the finished scene (scene.py --camera ... --out)

and writes ``docs/screenshots/homestead_lookdev/``: one JPEG per frame, ``view_<camera>_<what>.jpg``
per view and ``progress_sheet.jpg``, all nine progress frames on one labelled sheet. Frames that
have not been rendered are skipped and named in the output. Needs Pillow only (no bpy)::

    python3 publish.py [--out DIR] [--quality 88] [--force]
"""
import argparse
import os

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
DOCS_DIR = os.path.normpath(os.path.join(HERE, "..", "..", "..", "docs", "screenshots", "homestead_lookdev"))

# file stem under progress/, label on the contact sheet
PROGRESS = (
    ("01a_blockout_first_pass", "01a  first-pass blockout"),
    ("01b_blockout", "01b  corrected blockout"),
    ("02_timber", "02  timber"),
    ("03_roof", "03  roof"),
    ("04_walls", "04  walls"),
    ("05_openings", "05  door and windows"),
    ("06_props", "06  props"),
    ("07_environment", "07  environment"),
    ("08_final", "08  final grade"),
)
# layout camera -> suffix of the published file
VIEWS = {"S2": "west", "S3": "walkup", "S4a": "wall", "S4b": "ground", "S4c": "roof", "S5": "back"}

SHEET_COLUMNS = 3
SHEET_CELL = (960, 540)
SHEET_GAP = 12
SHEET_BACKGROUND = (24, 24, 24)


def source_dir() -> str:
    """Where scene.py and blockout.py write (the same rule as blockout.out_dir)."""
    return os.environ.get("HOMESTEAD_OUT") or os.path.join(HERE, ".cache", "out")


def _font(size: int):
    for name in ("DejaVuSans-Bold.ttf", "LiberationSans-Bold.ttf"):
        try:
            return ImageFont.truetype(name, size)
        except OSError:
            continue
    return ImageFont.load_default(size)


def to_jpeg(src: str, dst: str, quality: int, force: bool = False) -> bool:
    """Save the image ``src`` as a progressive JPEG at ``dst``.

    Unless ``force``, a ``dst`` that is not older than ``src`` is left alone, so frames that were not
    re-rendered do not change in the repository. Returns whether the file was written.
    """
    if not force and os.path.exists(dst) and os.path.getmtime(dst) >= os.path.getmtime(src):
        return False
    Image.open(src).convert("RGB").save(dst, quality=quality, optimize=True, progressive=True)
    return True


def contact_sheet(frames, path: str, quality: int) -> None:
    """Lay ``frames`` (``(image path, label)`` pairs) out on one sheet, row by row, and save it."""
    cw, ch = SHEET_CELL
    rows = -(-len(frames) // SHEET_COLUMNS)
    sheet = Image.new("RGB", (SHEET_COLUMNS * cw + (SHEET_COLUMNS + 1) * SHEET_GAP,
                              rows * ch + (rows + 1) * SHEET_GAP), SHEET_BACKGROUND)
    draw = ImageDraw.Draw(sheet)
    font = _font(26)
    for i, (src, label) in enumerate(frames):
        x = SHEET_GAP + (i % SHEET_COLUMNS) * (cw + SHEET_GAP)
        y = SHEET_GAP + (i // SHEET_COLUMNS) * (ch + SHEET_GAP)
        sheet.paste(Image.open(src).convert("RGB").resize(SHEET_CELL, Image.LANCZOS), (x, y))
        left, top, right, bottom = draw.textbbox((0, 0), label, font=font)
        draw.rectangle((x, y + ch - (bottom - top) - 22, x + (right - left) + 28, y + ch), fill=(0, 0, 0))
        draw.text((x + 14, y + ch - (bottom - top) - 13 - top), label, font=font, fill=(240, 240, 240))
    sheet.save(path, quality=quality, optimize=True, progressive=True)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", default=DOCS_DIR, help="folder to write the JPEGs to (default the docs screenshots)")
    ap.add_argument("--quality", type=int, default=88, help="JPEG quality (default 88)")
    ap.add_argument("--force", action="store_true", help="rewrite JPEGs that are already up to date")
    args = ap.parse_args(argv)
    src = source_dir()
    os.makedirs(args.out, exist_ok=True)
    missing, sheet, written, sheet_stale = [], [], [], False
    jobs = [(os.path.join(src, "progress", stem + ".png"), stem + ".jpg", label) for stem, label in PROGRESS]
    jobs += [(os.path.join(src, "views", camera + ".png"), "view_%s_%s.jpg" % (camera.lower(), what), None)
             for camera, what in VIEWS.items()]
    for png, name, label in jobs:
        if not os.path.exists(png):
            missing.append(png)
            continue
        if to_jpeg(png, os.path.join(args.out, name), args.quality, args.force):
            written.append(name)
            sheet_stale = sheet_stale or bool(label)
        if label:
            sheet.append((png, label))
    if sheet and (sheet_stale or not os.path.exists(os.path.join(args.out, "progress_sheet.jpg"))):
        contact_sheet(sheet, os.path.join(args.out, "progress_sheet.jpg"), args.quality)
        written.append("progress_sheet.jpg")
    print("wrote %d file(s) to %s%s" % (len(written), args.out, ": " + ", ".join(written) if written else ""))
    for png in missing:
        print("not rendered yet:", png)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
