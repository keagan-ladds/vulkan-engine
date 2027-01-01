#!/usr/bin/env python3
"""Makes files of the biomes, sub-biomes and plants that older scenes have written out.

Biomes (.biome), sub-biomes (.subbiome), foliage (.foliage) and grass (.grass)
are files that scenes share. Scenes from before that have the biomes inside the
Terrain, and Foliage and GrassLayer objects. This script writes the files and
changes the scenes to list them; every scene keeps growing the same plants.

    python tools/convert_biomes.py <assets folder>              every scene in it
    python tools/convert_biomes.py <assets folder> scenes/a.json ...
    python tools/convert_biomes.py <assets folder> --check      only says what it would do

What is the same in several scenes becomes one file. What only shares a name
stays apart: the variant most scenes use gets foliage/Acacias.foliage, the
others foliage/<scene>/Acacias.foliage. A plant's file has the name its layer
had, since hand edits, areas and other plants refer to it.

Scripts that make scenes go on writing the old form: they use load_scene() and
save_scene(), which turn it into files and back.
"""

import argparse
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import convert_lods  # noqa: E402  (LODs and impostors are the models' settings)

FOLDERS = {"biome": "biomes", "subbiome": "biomes", "foliage": "foliage", "grass": "grass"}
SETTINGS = {"edgeMargin": ("foliageMargin", 45), "cellSize": ("foliageCellSize", 64),
            "colliderFocus": ("foliageFocus", "Player"), "preload": ("foliagePreload", True)}
GONE = ("Foliage", "GrassLayer", "BiomeVegetation")


def note(text):
    print("  " + text)


# ---- Scene files ----------------------------------------------------------------

def read_scene(path):
    """The scene, and how its file is written (so a converted one differs only where it has to)."""
    with open(path, encoding="utf-8", newline="") as f:
        text = f.read()
    indent = re.search(r"\n( +)\S", text)
    style = {"crlf": "\r\n" in text, "end": text.endswith("\n"), "indent": len(indent.group(1)) if indent else None}
    return json.loads(text), style


def write_scene(path, scene, style):
    compact = None if style["indent"] else (",", ":")
    text = json.dumps(scene, indent=style["indent"], separators=compact, ensure_ascii=False) + ("\n" if style["end"] else "")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text.replace("\n", "\r\n") if style["crlf"] else text)


def walk(objects):
    for o in objects:
        yield o
        yield from walk(o.get("children") or [])


# ---- Old rules ------------------------------------------------------------------

def pairs(spec):
    """"a:1, b:2" as [("a", 1.0), ("b", 2.0)]; a bare name means 1."""
    out = []
    for item in (spec or "").split(","):
        name, _, value = item.partition(":")
        if name.strip():
            out.append((name.strip(), float(value) if value.strip() else 1.0))
    return out


def name_seed(name):
    """The seed a foliage layer gets from its name when it has none (Vegetation.cpp, nameSeed)."""
    h = 2166136261
    for c in name.encode("utf-8"):
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h or 1


def densities(spec, biomes, subs):
    """What a layer's `biomes` rule comes to: its density in each biome, and what each sub-biome adds.

    The biomes' weights add up to 1, so a constant ("*:1") is the same as that much in every biome.
    """
    if not pairs(spec):
        return [1.0] * len(biomes), {}
    each, extra = [0.0] * len(biomes), {}
    for name, value in pairs(spec):
        if name == "*":
            each = [d + value for d in each]
        elif name in biomes:
            each[biomes.index(name)] += value
        elif name in subs:
            extra[name] = extra.get(name, 0.0) + value
        # (a name the terrain doesn't have never did anything)
    return [round(d, 6) for d in each], {k: round(v, 6) for k, v in extra.items()}


def key_of(value):
    """Content as a key: 45 and 45.0 are the same."""
    def plain(v):
        if isinstance(v, dict):
            return {k: plain(x) for k, x in v.items()}
        if isinstance(v, list):
            return [plain(x) for x in v]
        return int(v) if isinstance(v, float) and v.is_integer() else v
    return json.dumps(plain(value), sort_keys=True)


# ---- Files ----------------------------------------------------------------------

class Files:
    """The files to write: the same content under the same name is one file."""

    def __init__(self, assets, replace=()):
        self.assets = assets
        self.replace = {p.lower() for p in replace}  # (may be written over)
        self.wanted = {}  # (kind, name) -> [[content, [scenes]]]
        self.paths = {}   # (kind, name, key_of(content)) -> path

    def want(self, kind, name, content, scene):
        for entry in self.wanted.setdefault((kind, name), []):
            if entry[0] == content:
                entry[1].append(scene)
                return
        self.wanted[(kind, name)].append([content, [scene]])

    def path(self, kind, name, content):
        return self.paths[(kind, name, key_of(content))]

    def place(self, kinds):
        """Gives every file of these kinds a path."""
        taken = {p.lower() for p in self.paths.values()}
        for (kind, name), variants in sorted(self.wanted.items()):
            if kind not in kinds:
                continue
            file = re.sub(r'[<>:"/\\|?*]', "_", name) + "." + kind
            if file != name + "." + kind and kind in ("foliage", "grass"):
                note(f"'{name}' can't be a file's name: its layer is called '{file}' now")
            variants.sort(key=lambda v: (-len(v[1]), v[1][0]))
            for i, (content, scenes) in enumerate(variants):
                path = f"{FOLDERS[kind]}/{file}"
                on_disk = self.on_disk(path)
                if i > 0 or path.lower() in taken or (on_disk is not None and on_disk != content):
                    path = f"{FOLDERS[kind]}/{scenes[0]}/{file}"
                n = 2
                while path.lower() in taken or self.on_disk(path) not in (None, content):
                    path = f"{FOLDERS[kind]}/{scenes[0]}_{n}/{file}"
                    n += 1
                taken.add(path.lower())
                self.paths[(kind, name, key_of(content))] = path

    def on_disk(self, path):
        if path.lower() in self.replace:
            return None
        try:
            with open(os.path.join(self.assets, path), encoding="utf-8") as f:
                return json.load(f)
        except (OSError, ValueError):
            return None

    def write(self):
        count = 0
        for (kind, name), variants in self.wanted.items():
            for content, _ in variants:
                file = os.path.join(self.assets, self.path(kind, name, content))
                os.makedirs(os.path.dirname(file), exist_ok=True)
                with open(file, "w", encoding="utf-8", newline="\n") as f:
                    f.write(json.dumps(content, indent=2, ensure_ascii=False) + "\n")
                count += 1
        return count


# ---- One scene ------------------------------------------------------------------

class Scene:
    """An old scene's biomes and plants, taken apart."""

    def __init__(self, stem, scene):
        self.stem, self.scene = stem, scene
        objects = list(walk(scene.get("objects", [])))
        terrains = [o for o in objects if o.get("type") == "Terrain"]
        self.terrain = terrains[0] if terrains else None
        self.old = [o for o in objects if o.get("type") in GONE]
        self.plants = []  # (kind, name, content, densities, extras)
        if not self.terrain:
            return
        fields = self.terrain.setdefault("fields", {})
        self.biomes = [b for b in fields.get("biomes") or [] if "asset" not in b]
        self.listed = [b for b in fields.get("biomes") or [] if "asset" in b]
        self.subs = [b for b in fields.get("subBiomes") or [] if "asset" not in b]
        self.names = [b.get("name", "Biome") for b in self.biomes]
        sub_names = [b.get("name", "") for b in self.subs]
        layers = []
        for o in self.old:
            if o["type"] == "GrassLayer":
                layers.append(("grass", o["name"], o.get("active", True), o.get("fields", {})))
            elif o["type"] == "Foliage":
                for child in walk(o.get("children") or []):
                    for c in child.get("components") or []:
                        if c.get("type") == "FoliageType":
                            on = o.get("active", True) and child.get("active", True) and c.get("enabled", True)
                            layers.append(("foliage", child["name"], on, c.get("fields", {})))
        if layers and not self.names:
            self.biomes, self.names = [{"name": "Ground"}], ["Ground"]  # (there was one plain biome)
        seen = {"foliage": [], "grass": []}
        self.votes = convert_lods.new_votes()
        for kind, name, on, old in layers:
            if not on:
                note(f"{stem}: {kind} '{name}' was switched off and is left out")
                continue
            content = {"version": 1, **{k: v for k, v in old.items() if k != "biomes"}}
            convert_lods.take(kind, content, self.votes)
            if kind == "foliage" and content.get("avoid"):
                # Only layers before this one counted.
                kept = [(n, r) for n, r in pairs(content["avoid"]) if n in seen[kind]]
                if len(kept) != len(pairs(content["avoid"])):
                    content["avoid"] = ", ".join(f"{n}:{r:g}" for n, r in kept)
            own = name
            while own in seen[kind]:
                own += " 2"
            if own != name:
                note(f"{stem}: a second {kind} layer '{name}' is called '{own}' now")
                if kind == "foliage" and not content.get("seed"):
                    content["seed"] = name_seed(name)
            seen[kind].append(own)
            self.plants.append((kind, own, content, *densities(old.get("biomes"), self.names, sub_names)))

    def todo(self):
        return self.terrain is not None and bool(self.biomes or self.subs or self.old)

    def want_plants(self, files):
        for kind, name, content, _, _ in self.plants:
            files.want(kind, name, content, self.stem)

    def want_biomes(self, files):
        self.files = {"biome": [], "subbiome": []}
        for i, b in enumerate(self.biomes):
            content = {"version": 1, **{k: v for k, v in b.items() if k not in ("foliage", "grass")}}
            for kind in ("foliage", "grass"):
                grows = list(b.get(kind) or [])
                for k, name, plant, each, extra in self.plants:
                    # (One that grows nowhere by itself is still listed once: it may have been placed by hand.)
                    if k == kind and (each[i] != 0 or (i == 0 and not any(each) and not extra)):
                        grows.append({"type": files.path(kind, name, plant), "density": each[i]})
                if grows:
                    content[kind] = grows
            self.add(files, "biome", self.names[i], content)
        for b in self.subs:
            content = {"version": 1, **b}
            for kind, key in (("foliage", "extraFoliage"), ("grass", "extraGrass")):
                grows = [{"type": files.path(kind, name, plant), "density": extra[b["name"]]}
                         for k, name, plant, _, extra in self.plants if k == kind and extra.get(b["name"])]
                if grows:
                    content[key] = grows
            self.add(files, "subbiome", b["name"], content)

    def add(self, files, kind, name, content):
        files.want(kind, name, content, self.stem)
        self.files[kind].append((name, content))

    def rewrite(self, files):
        """The scene with the files instead."""
        fields = self.terrain["fields"]
        fields["biomes"] = [{"asset": files.path("biome", *f)} for f in self.files["biome"]] + self.listed
        if self.files["subbiome"]:
            fields["subBiomes"] = ([{"asset": files.path("subbiome", *f)} for f in self.files["subbiome"]] +
                                   [b for b in fields["subBiomes"] if "asset" in b])
        homeless, components = [], self.terrain.setdefault("components", [])
        for o in self.old:
            if o["type"] != "GrassLayer":
                for key, (new, standard) in SETTINGS.items():
                    if o.get("fields", {}).get(key, standard) != standard:
                        fields[new] = o["fields"][key]
            components += o.get("components") or []  # (hand edits)
            for child in o.get("children") or []:
                if not any(c.get("type") == "FoliageType" for c in child.get("components") or []):
                    homeless.append(child)
                    note(f"{self.stem}: '{child['name']}' was under '{o['name']}' and stands alone now")
        if not components:
            del self.terrain["components"]

        def kept(objects):
            out = [o for o in objects if o.get("type") not in GONE]
            for o in out:
                if o.get("children"):
                    o["children"] = kept(o["children"])
            return out

        self.scene["objects"] = kept(self.scene["objects"]) + homeless


# ---- For scripts ----------------------------------------------------------------

def files_of(assets, scene):
    """The biome and plant files a scene uses, by itself and through its biomes."""
    found = set()
    for o in walk(scene.get("objects") or []) if isinstance(scene, dict) else ():
        fields = o.get("fields") or {} if o.get("type") == "Terrain" else {}
        for b in (fields.get("biomes") or []) + (fields.get("subBiomes") or []):
            if "asset" not in b or b["asset"] in found:
                continue
            found.add(b["asset"])
            try:
                with open(os.path.join(assets, b["asset"]), encoding="utf-8") as f:
                    content = json.load(f)
            except (OSError, ValueError):
                continue
            for key in ("foliage", "grass") if b["asset"].endswith(".biome") else ("extraFoliage", "extraGrass", "foliage", "grass"):
                plants = content.get(key) or []
                found |= {p["type"] for p in plants if p["type"] != "*"} if isinstance(plants, list) else set()  # (a number in older sub-biomes)
    return found


def scene_files(assets):
    return sorted(os.path.join(folder, n) for folder, _, names in os.walk(os.path.join(assets, "scenes")) for n in names if n.endswith(".json"))


def load_scene(path):
    """Reads a scene (in an assets folder's scenes/) in the old form: its biomes and plants written out in it."""
    return expand(os.path.dirname(os.path.dirname(os.path.abspath(path))), read_scene(path)[0])


def save_scene(path, scene, **how):
    """Writes a scene that is in the old form, its biomes and plants as files.

    Files that only this scene used are written over; ones that others use too stay as they are.
    `how`: for json.dump (indent, separators...).
    """
    folder = os.path.dirname(os.path.abspath(path))
    assets = os.path.dirname(folder)
    mine = set()
    if os.path.isfile(path):
        mine = files_of(assets, read_scene(path)[0])
        for other in scene_files(assets):
            if os.path.abspath(other) != os.path.abspath(path):
                mine -= files_of(assets, read_scene(other)[0])
    os.makedirs(folder, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(scene, f, **how)
        f.write("\n")
    if os.path.basename(folder) != "scenes":
        note(f"{path} is in no assets folder: its biomes and plants stay in it, and only convert_biomes.py can read them")
        return
    convert(assets, [os.path.relpath(path, assets)], replace=mine)
    for left in sorted(mine - files_of(assets, read_scene(path)[0])):
        note(f"{left} is not used any more")


def convert(assets, scenes=None, check=False, replace=()):
    """Converts scenes (paths under `assets`; None: all of scenes/). Returns how many files it made.

    `replace`: files there are that may be written over.
    """
    if scenes is None:
        scenes = [os.path.relpath(p, assets) for p in scene_files(assets)]
    files, work = Files(assets, replace), []
    for name in scenes:
        path = os.path.join(assets, name)
        scene, style = read_scene(path)
        if not isinstance(scene, dict) or not isinstance(scene.get("objects"), list):
            continue
        s = Scene(os.path.splitext(os.path.basename(name))[0], scene)
        if s.todo():
            work.append((path, style, s))
        elif s.old:
            note(f"{s.stem}: plants without a terrain grow nothing and are left as they are")
    votes = convert_lods.new_votes()
    for _, _, s in work:
        s.want_plants(files)
        for model, each in s.votes.items():
            votes[model] += each
    convert_lods.write_models(assets, votes, check)
    files.place(("foliage", "grass"))
    for _, _, s in work:
        s.want_biomes(files)
    files.place(("biome", "subbiome"))
    for path, style, s in work:
        s.rewrite(files)
        if not check:
            write_scene(path, s.scene, style)
        print(f"{s.stem}: {len(s.biomes)} biomes, {len(s.subs)} sub-biomes, {len(s.plants)} plants")
    return len(files.paths) if check else files.write()


def spec_of(each, extra):
    """A layer's old `biomes` rule. `each`: [(biome, density)], `extra`: [(sub-biome, density)]."""
    counts = {}
    for _, d in each:
        counts[d] = counts.get(d, 0) + 1
    base = max(counts, key=counts.get) if counts else 0  # (what most have is "*", unless they have none of it)
    parts = [f"*:{base:g}"] if base else []
    parts += [f"{name}:{round(d - base, 9):g}" for name, d in each if d != base]
    return ", ".join(parts + [f"{name}:{d:g}" for name, d in extra]) or "*:0"


def in_order(plants):
    """Foliage (path -> content) with those that others avoid before them."""
    names = {os.path.splitext(os.path.basename(p))[0]: p for p in plants}
    out = []

    def add(path, above=()):
        if path in out or path in above:
            return
        for name, _ in pairs(plants[path].get("avoid")):
            if name in names:
                add(names[name], (*above, path))
        out.append(path)

    for path in plants:
        add(path)
    return out


def expand(assets, scene):
    """A converted scene (as JSON) in the old form."""
    def load(path):
        with open(os.path.join(assets, path), encoding="utf-8") as f:
            content = json.load(f)
        content.pop("version", None)
        content.setdefault("name", os.path.splitext(os.path.basename(path))[0])
        return content

    for terrain in [o for o in walk(scene.get("objects", [])) if o.get("type") == "Terrain"][:1]:
        fields = terrain.setdefault("fields", {})
        if not all("asset" in b for b in fields.get("biomes") or [{}]):
            return scene
        grows = {}  # (kind, path) -> {"Savannah": 1, ...}, of biomes and sub-biomes
        for key, lists in (("biomes", ("foliage", "grass")), ("subBiomes", ("extraFoliage", "extraGrass"))):
            out = [load(b["asset"]) for b in fields.get(key) or []]
            for b in out:
                for kind, name in zip(("foliage", "grass"), lists):
                    for p in b.pop(name, None) or []:
                        grows.setdefault((kind, p["type"]), ({}, {}))[key == "subBiomes"][b["name"]] = p.get("density", 1)
            if key in fields:
                fields[key] = out
        base = {"active": True, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}
        settings = {old: fields.pop(new, standard) for old, (new, standard) in SETTINGS.items()}
        foliage = {"id": f"{name_seed('foliage'):016x}", "type": "Foliage", "name": "Foliage", **base, "fields": settings, "children": []}
        edits = [c for c in terrain.get("components") or [] if c.get("type") == "FoliageEdits"]
        if edits:
            foliage["components"] = edits
            terrain["components"] = [c for c in terrain["components"] if c.get("type") != "FoliageEdits"]
        names = [b["name"] for b in fields.get("biomes") or []]
        plants = {kind: {p: load(p) for k, p in grows if k == kind} for kind in ("foliage", "grass")}
        for kind, path in [("foliage", p) for p in in_order(plants["foliage"])] + [("grass", p) for p in plants["grass"]]:
            content, (each, extra) = plants[kind][path], grows[(kind, path)]
            name = os.path.splitext(os.path.basename(path))[0]
            content.pop("name", None)
            content["biomes"] = spec_of([(n, each.get(n, 0)) for n in names], extra.items())
            o = {"id": f"{name_seed(path):016x}", "type": "GrassLayer" if kind == "grass" else "GameObject", "name": name, **base}
            if kind == "grass":
                scene["objects"].append({**o, "fields": content})
            else:
                foliage["children"].append({**o, "components": [{"type": "FoliageType", "enabled": True, "fields": content}]})
        if foliage["children"]:
            scene["objects"].append(foliage)
    return scene


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("assets", help="the project's assets folder")
    parser.add_argument("scenes", nargs="*", help="scenes under it (none: all)")
    parser.add_argument("--check", action="store_true", help="write nothing, only say what it would do")
    args = parser.parse_args()
    if not os.path.isdir(args.assets):
        sys.exit(f"{args.assets} is not a folder")
    count = convert(args.assets, args.scenes or None, args.check)
    print(f"{count} files" + (" to make" if args.check else " made") if count else "Nothing to convert")


if __name__ == "__main__":
    main()
