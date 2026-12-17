#!/usr/bin/env python3
"""Turns an NPC trace into a top-down video (docs/19-npc-architecture.md, "Watching it").

Record a trace with the game (SAVANNA_AI_TRACE, sandbox/src/ai/Trace.hpp), then:

    python3 tools/ai_replay.py trace.jsonl out.mp4 [--speed 2] [--fps 30] [--title "..."]

The map is the navmesh seen from above: walkable ground light, buildings,
fences and anything else in the way dark (beyond the navmesh: neutral), roads a darker band and patrol
routes white dashes. NPCs are dots in their faction's
colour with a tick for where they face (a ring: in a vehicle; a white ring
round the dot: in cover; a cross: dead),
vehicles are boxes, sites are circles coloured by their alarm (green calm,
amber alert, red combat), and shots are tracers (a red flash where they hurt
someone). Squads asleep off-screen (sandbox/src/ai/Director.hpp) are hollow
diamonds (a box: riding in their vehicle; a dot inside: unloaded) labelled with their size; the
player is a yellow diamond, with the Director's wake range (green) and sleep
range (grey) round it. The panel on the right has the clock, the sites, every
NPC's goal and health (or "off-screen"), the squads off-screen, and the latest
log lines (Npc::log and the Director's).

Needs Pillow and ffmpeg. --frame <seconds> writes one PNG instead (for a look).
"""
from __future__ import annotations

import argparse
import bisect
import json
import math
import re
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

W, H = 1280, 720
MAP = 720                 # the map panel: MAP x MAP on the left
SS = 2                    # the map is drawn this many times larger, then scaled down (smooth edges)
PANEL_BG = (28, 30, 27)
WALK, BLOCKED, OUTSIDE = (198, 172, 126), (88, 92, 70), (160, 146, 108)
ROAD, ROUTE = (172, 146, 104), (250, 248, 235)
FACTIONS = {  # id -> (colour, label)
    "ridge_volunteers": ((66, 135, 235), "Ridge Volunteers"),
    "salt_road_gang": ((228, 72, 52), "Salt Road Gang"),
    "villagers": ((240, 240, 240), "Villagers"),
    "player": ((250, 215, 60), "Drifter"),
}
ALARM = {"calm": (90, 200, 110), "alert": (240, 190, 60), "combat": (235, 60, 50)}


def font(size: int, bold: bool = False) -> ImageFont.ImageFont:
    for name in (("DejaVuSans-Bold.ttf" if bold else "DejaVuSans.ttf"), "LiberationSans-Regular.ttf"):
        for folder in ("/usr/share/fonts/truetype/dejavu/", "/usr/share/fonts/truetype/liberation/", ""):
            try:
                return ImageFont.truetype(folder + name, size)
            except OSError:
                pass
    return ImageFont.load_default(size=size)


def read_trace(path: str):
    grid, frames = None, []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            d = json.loads(line)
            if "map" in d:
                grid = d["map"]
            else:
                frames.append(d)
    if not frames:
        sys.exit("ai_replay: no frames in " + path)
    return grid, frames


def view_box(grid, frames):
    """The world square to show: everything that moved, with a margin, kept inside the map."""
    xs, zs = [], []
    for fr in frames:
        for n in fr["npcs"]:
            xs.append(n[2]), zs.append(n[3])
        for v in fr["vehicles"]:
            xs.append(v[1]), zs.append(v[2])
        for s in fr["sites"]:
            xs += [s[2] - s[4], s[2] + s[4]]
            zs += [s[3] - s[4], s[3] + s[4]]
        for k in fr.get("tokens", []):
            xs.append(k[2]), zs.append(k[3])
    x0, x1, z0, z1 = min(xs) - 10, max(xs) + 10, min(zs) - 10, max(zs) + 10
    if grid:
        gx1, gz1 = grid["x0"] + grid["w"] * grid["cell"], grid["z0"] + grid["h"] * grid["cell"]
        x0, x1, z0, z1 = max(x0, grid["x0"]), min(x1, gx1), max(z0, grid["z0"]), min(z1, gz1)
    size = max(x1 - x0, z1 - z0, 20.0)
    cx, cz = 0.5 * (x0 + x1), 0.5 * (z0 + z1)
    return cx - size / 2, cz - size / 2, size


def base_map(grid, box):
    """The navmesh map, scaled into the map panel (at SS times the size)."""
    x0, z0, size = box
    n = MAP * SS
    img = Image.new("RGB", (n, n), OUTSIDE)
    if not grid:
        return img
    cell, gx0, gz0 = grid["cell"], grid["x0"], grid["z0"]
    small = Image.new("RGB", (grid["w"], grid["h"]))
    # Beyond the navmesh's extent (the box round its walkable cells) is OUTSIDE, not BLOCKED.
    rows = grid["rows"]
    cols = [i for row in rows for i, c in enumerate(row) if c == "#"]
    lines = [j for j, row in enumerate(rows) if "#" in row]
    i0, i1 = (min(cols), max(cols)) if cols else (0, -1)
    j0, j1 = (min(lines), max(lines)) if lines else (0, -1)
    small.putdata([WALK if c == "#" else BLOCKED if i0 <= i <= i1 and j0 <= j <= j1 else OUTSIDE
                   for j, row in enumerate(rows) for i, c in enumerate(row)])
    # Crop/scale the grid to the box: the grid's pixel (i, j) is world (gx0 + i*cell, gz0 + j*cell).
    left, top = (x0 - gx0) / cell, (z0 - gz0) / cell
    span = size / cell
    img = small.transform((n, n), Image.Transform.EXTENT, (left, top, left + span, top + span), Image.Resampling.NEAREST,
                          fillcolor=OUTSIDE)
    # Roads under everything, patrol routes as dashes.
    d = ImageDraw.Draw(img)
    s = n / size
    px = lambda p: ((p[0] - x0) * s, (p[1] - z0) * s)  # noqa: E731
    for name, is_route, points in grid.get("paths", []):
        pts = [px(p) for p in points]
        if not is_route and len(pts) > 1:
            d.line(pts, fill=ROAD, width=int((4.5 if name == "Road" else 1.4) * s), joint="curve")  # (footpaths and tracks narrower)
    for name, is_route, points in grid.get("paths", []):
        pts = [px(p) for p in points]
        if is_route and len(pts) > 1:
            for k in range(0, len(pts) - 1, 2):
                d.line((pts[k], pts[k + 1]), fill=ROUTE, width=SS * 2)
    return img


class Replay:
    def __init__(self, grid, frames, title):
        self.frames = frames
        self.times = [f["t"] for f in frames]
        self.box = view_box(grid, frames)
        self.base = base_map(grid, self.box)
        self.title = title
        self.ranges = (grid or {}).get("director")  # sleep, wake, meet (m)
        self.f_title, self.f_big, self.f_text, self.f_small, self.f_label = font(22, True), font(18, True), font(14), font(12), font(11 * SS, True)
        # Notes with their times, and every NPC in order of first appearance.
        self.notes, self.roster = [], []
        for fr in frames:
            for line in fr.get("notes", []):
                self.notes.append((fr["t"], tidy(line)))
            for n in fr["npcs"]:
                if n[0] not in self.roster:
                    self.roster.append(n[0])
        self.note_times = [t for t, _ in self.notes]

    def to_px(self, x, z):
        x0, z0, size = self.box
        s = MAP * SS / size
        return (x - x0) * s, (z - z0) * s

    def at(self, t):
        """The state at time t: frame i's, with positions eased towards frame i+1's."""
        i = max(0, bisect.bisect_right(self.times, t) - 1)
        a = self.frames[i]
        b = self.frames[min(i + 1, len(self.frames) - 1)]
        k = 0.0 if b is a else max(0.0, min(1.0, (t - a["t"]) / max(b["t"] - a["t"], 1e-6)))
        nb = {n[0]: n for n in b["npcs"]}
        vb = {v[0]: v for v in b["vehicles"]}
        npcs = []
        for n in a["npcs"]:
            m = nb.get(n[0], n)
            npcs.append([n[0], n[1], lerp(n[2], m[2], k), lerp(n[3], m[3], k), lerp(n[4], m[4], k), lerp(n[5], m[5], k)] + n[6:])
        vehicles = []
        for v in a["vehicles"]:
            m = vb.get(v[0], v)
            vehicles.append([v[0], lerp(v[1], m[1], k), lerp(v[2], m[2], k), lerp(v[3], m[3], k), lerp(v[4], m[4], k)])
        # Shots of the last 0.3 s, with their age.
        shots = []
        j = i
        while j >= 0 and t - self.frames[j]["t"] < 0.3:
            for s in self.frames[j]["shots"]:
                shots.append((t - self.frames[j]["t"], s))
            j -= 1
        kb = {k[0]: k for k in b.get("tokens", [])}
        tokens = []
        for tk in a.get("tokens", []):
            m = kb.get(tk[0], tk)
            tokens.append([tk[0], tk[1], lerp(tk[2], m[2], k), lerp(tk[3], m[3], k)] + tk[4:])
        pb = b.get("players", [])
        players = [[lerp(p[0], (pb[j] if j < len(pb) else p)[0], k), lerp(p[1], (pb[j] if j < len(pb) else p)[1], k)] for j, p in enumerate(a.get("players", []))]
        return npcs, vehicles, a["sites"], shots, tokens, players

    def draw(self, t) -> Image.Image:
        npcs, vehicles, sites, shots, tokens, players = self.at(t)
        m = self.base.copy().convert("RGBA")
        over = Image.new("RGBA", m.size, (0, 0, 0, 0))
        d = ImageDraw.Draw(over)
        px = MAP * SS / self.box[2]  # pixels per metre
        for s in sites:
            c = ALARM.get(s[5], (200, 200, 200))
            x, y = self.to_px(s[2], s[3])
            r = s[4] * px
            d.ellipse((x - r, y - r, x + r, y + r), fill=c + (28,), outline=c + (220,), width=3 * SS)
            d.text((x, y - r - 6 * SS), "%s: %s" % (s[0], s[5]), fill=c + (255,), font=self.f_label, anchor="mb", stroke_width=2 * SS, stroke_fill=(20, 20, 20, 255))
        for p in players:  # the player, and the Director's ranges round them
            x, y = self.to_px(p[0], p[1])
            if self.ranges:
                for rng, c, label in ((self.ranges[0], (60, 60, 60), "sleeps beyond %d m"), (self.ranges[1], (40, 150, 70), "wakes within %d m")):
                    r = rng * px
                    d.ellipse((x - r, y - r, x + r, y + r), outline=c + (150,), width=2 * SS)
                    d.text((x, y + r + 2 * SS), label % rng, fill=c + (230,), font=self.f_label, anchor="mt")
            r = 7 * SS
            d.polygon([(x, y - r), (x + r, y), (x, y + r), (x - r, y)], fill=(250, 215, 60, 255), outline=(20, 20, 20, 255))
            d.text((x, y - r - 2 * SS), "player", fill=(250, 215, 60, 255), font=self.f_label, anchor="mb", stroke_width=2 * SS, stroke_fill=(20, 20, 20, 255))
        for tk in tokens:  # squads asleep off-screen
            colour = FACTIONS.get(tk[1], ((200, 200, 200), tk[1]))[0]
            x, y = self.to_px(tk[2], tk[3])
            fx, fz = norm(tk[4], tk[5])
            r = 9 * SS
            if tk[8]:  # riding
                d.rectangle((x - r, y - r, x + r, y + r), outline=colour + (255,), width=3 * SS)
            else:
                d.polygon([(x, y - r), (x + r, y), (x, y + r), (x - r, y)], outline=colour + (255,), width=3 * SS)
            d.line((x + fx * r, y + fz * r, x + fx * r * 2.0, y + fz * r * 2.0), fill=colour + (255,), width=2 * SS)
            unloaded = len(tk) > 9 and tk[9]
            if unloaded:  # its members unloaded with the world's tiles: a dot in the middle
                d.ellipse((x - 3 * SS, y - 3 * SS, x + 3 * SS, y + 3 * SS), fill=colour + (255,))
            d.text((x, y + r + 3 * SS), "%s x%d%s" % (tk[0], tk[6], " (unloaded)" if unloaded else ""), fill=colour + (255,), font=self.f_label, anchor="mt", stroke_width=2 * SS, stroke_fill=(20, 20, 20, 255))
        for v in vehicles:
            x, y = self.to_px(v[1], v[2])
            fx, fz = norm(v[3], v[4])
            corners = [(sx * 1.0, sz * 2.2) for sx, sz in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
            pts = [(x + (cx * -fz + cz * fx) * px, y + (cx * fx + cz * fz) * px) for cx, cz in corners]
            d.polygon(pts, fill=(58, 74, 50, 255), outline=(20, 26, 18, 255), width=2 * SS)
            d.line((x, y, x + fx * 2.2 * px, y + fz * 2.2 * px), fill=(210, 220, 190, 255), width=2 * SS)
        for age, s in shots:
            a = int(255 * (1.0 - age / 0.3))
            x0, y0 = self.to_px(s[0], s[1])
            x1, y1 = self.to_px(s[2], s[3])
            d.line((x0, y0, x1, y1), fill=(255, 236, 140, a), width=2 * SS)
            if s[4]:
                r = 5 * SS
                d.ellipse((x1 - r, y1 - r, x1 + r, y1 + r), fill=(255, 60, 40, a))
        for n in sorted(npcs, key=lambda n: not n[8]):  # the dead underneath
            colour = FACTIONS.get(n[1], ((200, 200, 200), n[1]))[0]
            x, y = self.to_px(n[2], n[3])
            r = max(0.55 * px, 5 * SS)
            if n[8]:  # dead
                g = tuple(int(0.45 * c + 50) for c in colour)
                d.line((x - r, y - r, x + r, y + r), fill=g + (255,), width=3 * SS)
                d.line((x - r, y + r, x + r, y - r), fill=g + (255,), width=3 * SS)
                continue
            fx, fz = norm(n[4], n[5])
            if n[9]:  # in a vehicle
                d.ellipse((x - r, y - r, x + r, y + r), outline=colour + (255,), width=3 * SS)
            else:
                if len(n) > 10 and n[10]:  # in cover: a white ring
                    rr = r + 3 * SS
                    d.ellipse((x - rr, y - rr, x + rr, y + rr), outline=(255, 255, 255, 230), width=2 * SS)
                d.ellipse((x - r, y - r, x + r, y + r), fill=colour + (255,), outline=(15, 15, 15, 255), width=SS)
                d.line((x, y, x + fx * r * 2.0, y + fz * r * 2.0), fill=(15, 15, 15, 255), width=2 * SS)
            d.text((x, y + r + 3 * SS), short(n[0]), fill=(255, 255, 255, 255), font=self.f_label, anchor="mt", stroke_width=2 * SS, stroke_fill=(20, 20, 20, 255))
        m = Image.alpha_composite(m, over).convert("RGB").resize((MAP, MAP), Image.Resampling.LANCZOS)
        img = Image.new("RGB", (W, H), PANEL_BG)
        img.paste(m, (0, 0))
        self.panel(ImageDraw.Draw(img), t, npcs, sites, tokens)
        return img

    def panel(self, d, t, npcs, sites, tokens):
        x, y = MAP + 20, 16
        d.text((x, y), self.title, fill=(240, 236, 220), font=self.f_title)
        d.text((W - 20, y + 4), "%5.1f s" % t, fill=(200, 200, 190), font=self.f_big, anchor="ra")
        y += 38
        for s in sites:
            c = ALARM.get(s[5], (200, 200, 200))
            d.rounded_rectangle((x, y, x + 12, y + 12), 3, fill=c)
            d.text((x + 20, y - 2), "%s (%s)" % (s[0], FACTIONS.get(s[1], (None, s[1]))[1]), fill=(225, 225, 215), font=self.f_text)
            d.text((W - 20, y - 2), s[5].upper(), fill=c, font=self.f_text, anchor="ra")
            y += 20
        y += 6
        by = {n[0]: n for n in npcs}
        for name in self.roster:
            n = by.get(name)
            if not n:  # asleep (or gone)
                d.ellipse((x, y + 3, x + 9, y + 12), outline=(110, 110, 105))
                d.text((x + 16, y), name, fill=(130, 130, 122), font=self.f_text)
                d.text((x + 215, y), "off-screen", fill=(130, 130, 122), font=self.f_text)
                y += 19
                continue
            colour = FACTIONS.get(n[1], ((200, 200, 200), ""))[0]
            dead = n[8]
            d.ellipse((x, y + 3, x + 9, y + 12), fill=(110, 110, 105) if dead else colour)
            d.text((x + 16, y), name, fill=(120, 120, 115) if dead else (230, 230, 220), font=self.f_text)
            d.text((x + 215, y), "dead" if dead else (n[6] + (" (in vehicle)" if n[9] else " (in cover)" if len(n) > 10 and n[10] else "")), fill=(150, 150, 140) if dead else (190, 200, 180), font=self.f_text)
            hx = W - 120
            d.rectangle((hx, y + 4, hx + 100, y + 11), fill=(60, 60, 56))
            if not dead:
                hp = max(0.0, min(1.0, n[7]))
                d.rectangle((hx, y + 4, hx + int(100 * hp), y + 11), fill=(90, 200, 110) if hp > 0.5 else (240, 190, 60) if hp > 0.25 else (235, 60, 50))
            y += 19
        for tk in tokens:
            colour = FACTIONS.get(tk[1], ((200, 200, 200), ""))[0]
            d.text((x, y), "off-screen: %s x%d, strength %.2f%s%s" % (tk[0], tk[6], tk[7], ", riding" if tk[8] else "",
                                                                  ", unloaded" if len(tk) > 9 and tk[9] else ""), fill=colour, font=self.f_text)
            y += 19
        y += 8
        d.line((x, y, W - 20, y), fill=(70, 72, 66), width=1)
        y += 8
        k = bisect.bisect_right(self.note_times, t)
        lines = max(1, (H - y - 10) // 17)
        for nt, text in self.notes[max(0, k - lines):k]:
            fade = max(0.45, 1.0 - (t - nt) / 20.0)
            d.text((x, y), "%5.1f" % nt, fill=tuple(int(c * fade) for c in (150, 150, 140)), font=self.f_small)
            d.text((x + 44, y), text[:70], fill=tuple(int(c * fade) for c in (225, 225, 210)), font=self.f_small)
            y += 17


def lerp(a, b, k):
    return a + (b - a) * k


def norm(x, z):
    length = math.hypot(x, z)
    return (x / length, z / length) if length > 1e-6 else (0.0, -1.0)


def short(name: str) -> str:
    return name.split()[-1] if " " in name and not name.split()[-1].isdigit() else name


def tidy(line: str) -> str:
    """'Dube: goal Engage at 1 2 3 (Patrol 0.10 ...)' -> 'Dube: goal Engage'."""
    line = re.sub(r" at -?[\d.]+ -?[\d.]+ -?[\d.]+ \(.*\)$", "", line)
    line = re.sub(r"(\d+\.\d)\d+", r"\1", line)  # 4.000000 -> 4.0
    return line


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("trace")
    ap.add_argument("out", help="an .mp4 (or a .png with --frame)")
    ap.add_argument("--speed", type=float, default=2.0, help="game seconds per video second")
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--start", type=float, default=0.0, help="game second to start at")
    ap.add_argument("--end", type=float, default=None, help="game second to stop at (default: the end)")
    ap.add_argument("--title", default="NPC replay")
    ap.add_argument("--frame", type=float, default=None, help="write the frame at this game second as a PNG")
    a = ap.parse_args(argv)
    grid, frames = read_trace(a.trace)
    r = Replay(grid, frames, a.title)
    if a.frame is not None:
        r.draw(a.frame).save(a.out)
        return 0
    end = a.end if a.end is not None else frames[-1]["t"]
    count = int((end - a.start) / a.speed * a.fps)
    ff = subprocess.Popen(["ffmpeg", "-loglevel", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (W, H), "-r", str(a.fps),
                           "-i", "-", "-c:v", "libx264", "-preset", "medium", "-crf", "20", "-pix_fmt", "yuv420p", "-movflags", "+faststart", a.out],
                          stdin=subprocess.PIPE)
    for i in range(count):
        ff.stdin.write(r.draw(a.start + i * a.speed / a.fps).tobytes())
    ff.stdin.close()
    return ff.wait()


if __name__ == "__main__":
    sys.exit(main())
