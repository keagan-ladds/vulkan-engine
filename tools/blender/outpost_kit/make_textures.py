"""
Textures of the outpost kit (tools/blender/outpost_kit/make_kit.py), written to
sandbox/assets/textures/outpost/ as <name>_albedo.jpg (sRGB), <name>_normal.jpg
(OpenGL convention, +Y up) and <name>_orm.jpg (R = ambient occlusion,
G = roughness, B = metallic).

    python3 tools/blender/outpost_kit/make_textures.py [--cache <folder>] [--only <name>,<name>...]

--only writes just those sets (the others, and corrugation.json, stay as they are).

The surfaces are photographed, tiling PBR sets from Poly Haven
(https://polyhaven.com, CC0): the script downloads their 1K maps
(api.polyhaven.com, dl.polyhaven.org; kept in the cache folder, by default
~/.cache/outpost_kit) and re-saves them under the kit's names. Only the tyre
rubber (a tread pattern no photo set has) is made from noise here. Needs numpy
and Pillow.

Every texture is meant to be mapped at a fixed size in metres (TILE_METRES
below, used by make_kit.py for the UVs), so texel density is the same on every
model of the kit. The albedos carry no baked dirt gradients or damage placed
for one model: grime, dust and rust come from the VE Painted overlays (dirt,
rust and brick below), masked by each model's vertex colours.
"""
import json
import os
import sys
import urllib.request

import numpy as np
from PIL import Image, ImageEnhance, ImageFilter

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "sandbox", "assets", "textures", "outpost")

# name -> (Poly Haven asset, metres one repeat covers along U and V, options)
#   "turn": the photo's grain runs across; turned a quarter so it runs along V.
#   "hue":  (from, to) hue in degrees: repaints what is near the `from` hue (other paint colours of the same metal).
#   "maps": which maps to keep (default all three).
#   "size": pixels (default 1024).
#   "wave": corrugated iron: half the depth of its ridges in metres. The ridges' count and position across
#           the tile are measured from the normal map and written to corrugation.json, for make_kit.py to
#           fold its sheets where the texture's ridges are.
#   "metal": (amount, roughness scale): bare metal in the photograph (grey, unsaturated pixels; rust and
#           paint are coloured) is written to the ORM's metal channel at `amount` and its roughness scaled.
#           The scanned sets leave the channel empty, which makes galvanised sheet shade like grey plastic.
#   "saturation": scales the albedo's colourfulness (dust is paler than the wet soil photographed).
SETS = {
    "tin": ("worn_corrugated_iron", 1.8, 1.8, {"wave": 0.012, "metal": (1.0, 0.72)}),  # galvanised corrugated iron, weathered; ridges along V
    "tin_rust": ("rusty_corrugated_iron", 4.0, 4.0, {"size": 2048, "wave": 0.008, "metal": (1.0, 0.8)}),  # the same, rusted through
    "tin_blue": ("corrugated_iron_03", 4.0, 4.0, {"size": 2048, "wave": 0.008}),  # painted pale blue
    "planks": ("old_planks_02", 2.0, 2.0, {}),              # grey weathered boards, running along V
    "timber": ("weathered_brown_planks", 0.9, 0.9, {"turn": True}),  # posts and beams, grain along V
    "plaster": ("painted_plaster_wall", 2.0, 2.0, {}),      # lime-washed plaster
    "burlap": ("hessian_230", 0.5, 0.5, {}),                # sandbags
    "concrete": ("dirty_concrete", 3.0, 3.0, {}),           # barriers, floor slabs, stones
    "painted_metal": ("green_metal_rust", 1.0, 1.0, {}),    # oil drums, tanks: chipped green paint
    "painted_metal_blue": ("green_metal_rust", 1.0, 1.0, {"hue": (115, 215), "maps": ("albedo",)}),
    "painted_metal_red": ("green_metal_rust", 1.0, 1.0, {"hue": (115, 6), "maps": ("albedo",)}),
    "reeds": ("bamboo_wall", 2.0, 2.0, {}),                 # cane screens, stalks along V
    "canvas": ("rough_linen", 0.6, 0.6, {}),                # tarpaulins, awnings: faded blue
    "canvas_tan": ("rough_linen", 0.6, 0.6, {"hue": (215, 32), "maps": ("albedo",)}),
    # The hero buildings (trading store, garage): painted masonry and joinery.
    "plaster_red": ("peeling_painted_wall", 2.4, 2.4, {}),  # oxide-red paint, cracked and peeling: the dado of a wall
    "brick_ochre": ("painted_worn_brick", 1.4, 1.4, {}),    # brickwork under worn ochre paint
    "planks_green": ("green_rough_planks", 1.6, 1.6, {"turn": True}),  # doors, shutters, fascias: flaking green paint
    "planks_blue": ("blue_painted_planks", 1.6, 1.6, {"turn": True}),  # the same in weathered blue
    "shutter": ("rusted_shutter", 1.6, 1.6, {}),            # a roller door's slats (running along U), blue paint rusting through
    "floor": ("concrete_floor_worn_001", 3.0, 3.0, {}),     # a worn screed floor
    # The construction kit's masonry (sandbox/shaders/masonry.frag draws the blocks; these are their surfaces).
    "mud": ("clay_block_wall", 2.0, 2.0, {"maps": ("albedo", "normal")}),   # sun-dried mud, cracked
    "mud_render": ("clay_plaster", 2.0, 2.0, {"maps": ("albedo",)}),        # a smooth coat of the same mud
    # VE Painted overlays (world-space triplanar, albedo only).
    "dirt": ("red_dirt_mud_01", 1.5, 1.5, {"maps": ("albedo",), "size": 512, "saturation": 0.6}),
    "rust": ("rust_coarse_01", 2.2, 2.2, {"maps": ("albedo",), "size": 512}),
    "brick": ("damaged_plaster", 1.85, 1.85, {"maps": ("albedo",)}),
}

# name -> (pixels, metres one repeat covers along U and V)
TILE_METRES = {name: (s[3].get("size", 1024), s[1], s[2]) for name, s in SETS.items()}
TILE_METRES["rubber"] = (256, 0.5, 0.25)  # tyres: U around the tread
WAVES = {}  # corrugated sets -> {"count", "phase", "amplitude"} (see "wave" above), filled by main()
# Sets that share another's normal and ORM maps.
SHARED_MAPS = {"painted_metal_blue": "painted_metal", "painted_metal_red": "painted_metal", "canvas_tan": "canvas"}


def value_noise(size, cells_x, cells_y, rng):
    """Tiling value noise, 0..1, `cells` lattice cells across the image."""
    grid = rng.random((cells_y, cells_x))
    xs = np.arange(size) * cells_x / size
    ys = np.arange(size) * cells_y / size
    x0 = np.floor(xs).astype(int)
    y0 = np.floor(ys).astype(int)
    fx = xs - x0
    fy = ys - y0
    fx = fx * fx * (3 - 2 * fx)
    fy = fy * fy * (3 - 2 * fy)
    x1 = (x0 + 1) % cells_x
    y1 = (y0 + 1) % cells_y
    a = grid[np.ix_(y0, x0)]
    b = grid[np.ix_(y0, x1)]
    c = grid[np.ix_(y1, x0)]
    d = grid[np.ix_(y1, x1)]
    top = a + (b - a) * fx[None, :]
    bottom = c + (d - c) * fx[None, :]
    return top + (bottom - top) * fy[:, None]


def fbm(size, cells_x, cells_y, rng, octaves=5, gain=0.5):
    """Fractal noise, 0..1 (roughly): octaves of value_noise, each twice as fine."""
    total = np.zeros((size, size))
    amp, norm = 1.0, 0.0
    for _ in range(octaves):
        if cells_x > size // 2 or cells_y > size // 2:
            break
        total += amp * value_noise(size, cells_x, cells_y, rng)
        norm += amp
        amp *= gain
        cells_x *= 2
        cells_y *= 2
    return total / norm


def remap(x, lo, hi):
    """0 below lo, 1 above hi, smooth in between."""
    t = np.clip((x - lo) / (hi - lo), 0.0, 1.0)
    return t * t * (3 - 2 * t)


def mix(a, b, t):
    """Per pixel blend of colours / values a and b by t (0..1)."""
    if np.ndim(a) == 1 or np.ndim(b) == 1 or (np.ndim(a) == 3 or np.ndim(b) == 3):
        t = t[..., None]
    return a * (1 - t) + b * t


def col(r, g, b):
    return np.array([r, g, b], dtype=float)


def uv_grid(size):
    v, u = np.mgrid[0:size, 0:size] / size
    return u, v


def blur(a, radius):
    """Tiling box blur (twice: close to a Gaussian)."""
    for _ in range(2):
        for axis in (0, 1):
            acc = np.zeros_like(a)
            for d in range(-radius, radius + 1):
                acc += np.roll(a, d, axis)
            a = acc / (2 * radius + 1)
    return a


# --- output --------------------------------------------------------------------

def normal_from_height(height, strength):
    """Tangent-space normal map of a tiling height field (`strength` in texels of height per unit)."""
    dx = (np.roll(height, -1, 1) - np.roll(height, 1, 1)) * 0.5 * strength
    dy = (np.roll(height, -1, 0) - np.roll(height, 1, 0)) * 0.5 * strength
    # Image rows go down, V goes up: +Y of the normal map points up the image.
    n = np.stack([-dx, dy, np.ones_like(height)], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    return n * 0.5 + 0.5


def ao_from_height(height, radius, amount):
    """Darkens what lies below its surroundings."""
    return np.clip(1.0 - np.clip(blur(height, radius) - height, 0, 1) * amount, 0, 1)


def save(name, albedo, height, normal_strength, roughness, metallic=0.0, ao=None):
    os.makedirs(OUT, exist_ok=True)
    size = albedo.shape[0]
    srgb = np.clip(albedo, 0, 1) ** (1 / 2.2)
    Image.fromarray((srgb * 255 + 0.5).astype(np.uint8)).save(os.path.join(OUT, f"{name}_albedo.png"), optimize=True)
    n = normal_from_height(height, normal_strength)
    Image.fromarray((n * 255 + 0.5).astype(np.uint8)).save(os.path.join(OUT, f"{name}_normal.png"), optimize=True)
    if ao is None:
        ao = np.ones((size, size))
    orm = np.stack([ao, np.broadcast_to(roughness, (size, size)), np.broadcast_to(metallic, (size, size))], -1)
    Image.fromarray((np.clip(orm, 0, 1) * 255 + 0.5).astype(np.uint8)).save(os.path.join(OUT, f"{name}_orm.png"), optimize=True)
    print(f"  {name}: {size}x{size}")


# --- the textures --------------------------------------------------------------

def rubber():
    size = TILE_METRES["rubber"][0]
    rng = np.random.default_rng(17)
    u, v = uv_grid(size)
    # Tread blocks: chevrons across the middle band of V, smooth side walls outside it.
    band = remap(1 - np.abs(v - 0.5) * 2, 0.25, 0.35)
    chevron = np.sin((u * 16 + np.abs(v - 0.5) * 6) * 2 * np.pi)
    blocks = remap(chevron, -0.2, 0.2) * band
    groove = (1 - remap(np.abs(v - 0.5), 0.0, 0.03)) * band
    dust = fbm(size, 6, 6, rng, 4)
    black = mix(col(0.035, 0.035, 0.035), col(0.075, 0.07, 0.065), fbm(size, 20, 20, rng, 3))
    albedo = mix(black, col(0.30, 0.22, 0.15), remap(dust, 0.45, 0.8) * 0.45)
    albedo *= (0.8 + 0.2 * blocks)[..., None]
    height = blocks * 0.8 - groove * 0.5
    save("rubber", albedo, height, 5.0, 0.88, 0.0, 0.7 + 0.3 * blocks)




# --- Poly Haven ----------------------------------------------------------------

def fetch(url, path):
    if os.path.isfile(path) and os.path.getsize(path) > 0:
        return
    request = urllib.request.Request(url, headers={"User-Agent": "outpost-kit-textures"})
    with urllib.request.urlopen(request, timeout=120) as response:
        data = response.read()
    with open(path + ".part", "wb") as f:
        f.write(data)
    os.replace(path + ".part", path)


def source(asset, kind, cache, res="1k"):
    """The JPEG of one map ("Diffuse", "nor_gl", "arm") of a Poly Haven texture, downloaded once."""
    index = os.path.join(cache, f"{asset}.json")
    fetch(f"https://api.polyhaven.com/files/{asset}", index)
    with open(index) as f:
        files = json.load(f)
    path = os.path.join(cache, f"{asset}_{kind}_{res}.jpg")
    fetch(files[kind][res]["jpg"]["url"], path)
    return Image.open(path).convert("RGB")


def repaint(img, hue_from, hue_to):
    """Moves colours near `hue_from` (degrees) to `hue_to`; greys and other hues (rust) stay."""
    hsv = np.asarray(img.convert("HSV"), dtype=float)
    h = hsv[..., 0] * (360.0 / 255.0)
    near = np.clip(1.0 - np.abs((h - hue_from + 180.0) % 360.0 - 180.0) / 60.0, 0.0, 1.0)
    near = near * near * (3 - 2 * near)
    hsv[..., 0] = ((h + ((hue_to - hue_from + 180.0) % 360.0 - 180.0) * near) % 360.0) * (255.0 / 360.0)
    return Image.fromarray(hsv.astype(np.uint8), "HSV").convert("RGB")


def photographed(name, cache):
    asset, _, _, opt = SETS[name]
    size = opt.get("size", 1024)
    for kind, src, quality in (("albedo", "Diffuse", 88), ("normal", "nor_gl", 90), ("orm", "arm", 85)):
        if kind not in opt.get("maps", ("albedo", "normal", "orm")):
            continue
        img = source(asset, src, cache, "2k" if size > 1024 else "1k")
        if opt.get("turn"):
            img = img.transpose(Image.ROTATE_90)
            if kind == "normal":  # the vectors turn with the picture: (x, y) -> (-y, x)
                r, g, b = img.split()
                img = Image.merge("RGB", (g.point(lambda v: 255 - v), r, b))
        if kind == "albedo" and "hue" in opt:
            img = repaint(img, *opt["hue"])
        if kind == "albedo" and "saturation" in opt:
            img = ImageEnhance.Color(img).enhance(opt["saturation"])
        if img.size[0] != size:
            img = img.resize((size, size), Image.LANCZOS)
        if kind == "albedo":
            albedo = img
        if kind == "orm" and "metal" in opt:
            amount, rough_scale = opt["metal"]
            hsv = np.asarray(albedo.convert("HSV"), dtype=float) / 255.0
            # Bare zinc is grey; rust, soil and paint have colour. Dark crevices aren't clean metal either.
            bare = (1.0 - np.clip((hsv[..., 1] - 0.16) / 0.2, 0.0, 1.0)) * np.clip((hsv[..., 2] - 0.2) / 0.15, 0.0, 1.0)
            bare = np.asarray(Image.fromarray((bare * 255).astype(np.uint8)).filter(ImageFilter.GaussianBlur(1.5)), dtype=float) / 255.0
            orm = np.asarray(img, dtype=float) / 255.0
            orm[..., 1] *= 1.0 - (1.0 - rough_scale) * bare
            orm[..., 2] = np.maximum(orm[..., 2], bare * amount)
            img = Image.fromarray((np.clip(orm, 0.0, 1.0) * 255 + 0.5).astype(np.uint8))
            print(f"    bare metal over {bare.mean() * 100:.0f} % of the sheet")
        img.save(os.path.join(OUT, f"{name}_{kind}.jpg"), quality=quality, optimize=True, subsampling=0 if kind == "normal" else 2)
        if kind == "normal" and "wave" in opt:
            # Ridges along V: the normal's x swings once per ridge across U. Height = cos(2 pi (count u + phase)).
            swing = (np.asarray(img, dtype=float)[..., 0] / 255.0 - 0.5).mean(axis=0)
            spectrum = np.fft.rfft(swing)
            spectrum[0] = 0.0
            count = int(np.abs(spectrum).argmax())
            phase = (np.angle(spectrum[count]) + np.pi / 2) / (2 * np.pi)
            WAVES[name] = {"count": count, "phase": round(float(phase % 1.0), 4), "amplitude": opt["wave"]}
    print(f"  {name}: {asset} (Poly Haven, CC0), {size}x{size}")


def main():
    cache = os.path.expanduser("~/.cache/outpost_kit")
    if "--cache" in sys.argv:
        cache = sys.argv[sys.argv.index("--cache") + 1]
    os.makedirs(cache, exist_ok=True)
    os.makedirs(OUT, exist_ok=True)
    print("Outpost kit textures ->", os.path.normpath(OUT))
    if "--only" in sys.argv:
        for name in sys.argv[sys.argv.index("--only") + 1].split(","):
            photographed(name, cache)
        return 0
    for name in SETS:
        photographed(name, cache)
    rubber()
    with open(os.path.join(OUT, "corrugation.json"), "w") as f:
        json.dump(WAVES, f, indent=2)
        f.write("\n")


if __name__ == "__main__":
    sys.exit(main())
