#!/usr/bin/env python3
"""Makes files of the music moods and ambient layers that older scenes have as objects.

Moods (.mood) and ambient layers (.ambience) are files that scenes share; a
scene has one Music Player and one Ambience Player that list them. Scenes from
before that have an object with a MusicMood or AmbientLayer component for each.
This script writes the files and changes the scenes; they sound the same.

    python tools/convert_audio.py <assets folder>              every scene in it
    python tools/convert_audio.py <assets folder> scenes/a.json ...
    python tools/convert_audio.py <assets folder> --check      only says what it would do

A file gets the name its object had, since music zones and code call a mood by
it. What is the same in several scenes becomes one file; what only shares a
name gets music/<scene>/Explore.mood.
"""

import argparse
import json
import os
import re
import sys
import zlib

from convert_biomes import key_of, note, read_scene, scene_files, walk, write_scene

KINDS = {
    "MusicMood": {"player": "MusicPlayer", "list": "moods", "extension": ".mood", "folder": "music", "object": "Music",
                  "defaults": {"tracks": "", "shuffle": True, "volume": 1.0, "fadeIn": 3.0, "gap": [8.0, 25.0]}},
    "AmbientLayer": {"player": "AmbiencePlayer", "list": "layers", "extension": ".ambience", "folder": "ambience", "object": "Ambience",
                     "defaults": {"loop": "", "oneShots": "", "interval": [3.0, 10.0], "distance": [10.0, 35.0], "heightRange": 4.0,
                                  "pitchVariation": 0.08, "volumeVariation": 0.3, "volume": 1.0, "bus": "Ambient", "fromHour": 0.0,
                                  "toHour": 24.0, "hourFade": 0.75, "biomes": "", "biomeRadius": 12.0, "parameters": "", "fadeTime": 3.0}},
}


def components(o, kind):
    return [c for c in o.get("components") or [] if c.get("type") == kind]


def plain(value):
    """0.15 for the 0.15000000596 that a scene saved by the editor has."""
    if isinstance(value, list):
        return [plain(v) for v in value]
    return float(f"{value:.6g}") if isinstance(value, float) else value


def content_of(component, kind):
    """A component's fields as its file's content: with the defaults for what the scene left out."""
    fields = component.get("fields") or {}
    return {**{k: plain(fields.get(k, v)) for k, v in KINDS[kind]["defaults"].items()}, "version": 1}


def file_name(name, extension):
    return re.sub(r'[<>:"/\\|?*;]', "_", name) + extension


def place(wanted, assets):
    """A path for each content: {(kind, name, key): path}. What most scenes use gets the plain one."""
    paths = {}
    for (kind, name), variants in wanted.items():
        k = KINDS[kind]
        for i, (key, scenes) in enumerate(sorted(variants.items(), key=lambda v: -len(v[1]))):
            folder = k["folder"] if i == 0 else k["folder"] + "/" + scenes[0]
            path = f"{folder}/{file_name(name, k['extension'])}"
            there = os.path.join(assets, path)
            if os.path.isfile(there):
                with open(there, encoding="utf-8") as f:
                    if key_of(json.load(f)) != key:
                        path = f"{k['folder']}/{scenes[0]} (converted)/{file_name(name, k['extension'])}"
            paths[(kind, name, key)] = path
    return paths


def rewrite(scene, paths):
    """Puts players in the place of the moods and layers."""
    for kind, k in KINDS.items():
        parents = {id(c): o for o in walk(scene["objects"]) for c in o.get("children") or []}
        old = [o for o in walk(scene["objects"]) if components(o, kind)]
        if not old:
            continue
        listed, start, stays = [], "", []
        for o in old:
            for c in components(o, kind):
                path = paths[(kind, o.get("name", ""), key_of(content_of(c, kind)))]
                if o.get("active", True) and c.get("enabled", True) and path not in listed:
                    listed.append(path)
                if (c.get("fields") or {}).get("playOnStart"):
                    start = os.path.splitext(os.path.basename(path))[0]
            o["components"] = [c for c in o["components"] if c.get("type") != kind]
            if o["components"] or o.get("children") or o.get("type", "GameObject") != "GameObject":
                stays.append(o.get("name", ""))  # (it has something else too)
                continue
            (parents[id(o)]["children"] if id(o) in parents else scene["objects"]).remove(o)
        if stays:
            note("kept for what else they have: " + ", ".join(stays))
        fields = {k["list"]: "; ".join(listed), "volume": 1.0}
        if kind == "MusicMood":
            fields["mood"] = start
        player = {"type": k["player"], "enabled": True, "fields": fields}
        # On the plain object that held them all, or a new one.
        holders = {id(parents[id(o)]): parents[id(o)] for o in old if id(o) in parents}
        holder = next(iter(holders.values())) if len(holders) == 1 else None
        if holder is not None and not holder.get("components") and holder.get("type", "GameObject") == "GameObject":
            holder["components"] = [player]
            if not holder.get("children"):
                holder.pop("children", None)
        else:
            made = f"{zlib.crc32((k['object'] + listed[0] if listed else k['object']).encode()):016x}"
            scene["objects"].append({"id": made, "type": "GameObject", "name": k["object"], "active": True, "position": [0, 0, 0],
                                     "rotation": [0, 0, 0, 1], "scale": [1, 1, 1], "components": [player]})


def convert(assets, scenes, check):
    """Converts scenes (paths under `assets`). Returns how many files it made."""
    wanted, work, contents = {}, [], {}
    for name in scenes:
        path = os.path.join(assets, name)
        scene, style = read_scene(path)
        if not isinstance(scene, dict) or not isinstance(scene.get("objects"), list):
            continue
        stem, found = os.path.splitext(os.path.basename(name))[0], 0
        for o in walk(scene["objects"]):
            for kind in KINDS:
                for c in components(o, kind):
                    content = content_of(c, kind)
                    key = key_of(content)
                    contents[(kind, o.get("name", ""), key)] = content
                    wanted.setdefault((kind, o.get("name", "")), {}).setdefault(key, []).append(stem)
                    found += 1
        if found:
            work.append((path, style, scene))
            print(f"{stem}: {found} moods and layers")
    paths = place(wanted, assets)
    for path, style, scene in work:
        rewrite(scene, paths)
        if not check:
            write_scene(path, scene, style)
    for key, path in sorted(paths.items(), key=lambda p: p[1]):
        note(path)
        there = os.path.join(assets, path)
        if check or os.path.isfile(there):
            continue
        os.makedirs(os.path.dirname(there), exist_ok=True)
        with open(there, "w", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(contents[key], indent=2, sort_keys=True, ensure_ascii=False) + "\n")
    return len(paths)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("assets", help="a project's assets folder")
    parser.add_argument("scenes", nargs="*", help="scenes in it (none: all)")
    parser.add_argument("--check", action="store_true", help="change nothing")
    args = parser.parse_args()
    if not os.path.isdir(args.assets):
        sys.exit(f"{args.assets} is no folder")
    made = convert(args.assets, args.scenes or [os.path.relpath(p, args.assets) for p in scene_files(args.assets)], args.check)
    print(f"{made} files" + (" to make" if args.check else ""))


if __name__ == "__main__":
    main()
