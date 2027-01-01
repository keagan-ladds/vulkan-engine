#!/usr/bin/env python3
"""Moves LOD and impostor settings from plants and grass to the models they draw.

How a model changes its level of detail, and whether it has an impostor, is
set on the model: `<model>.model`, the Import section of the Assets panel.
Before that every .foliage and .grass file had its own (lodThresholds,
impostor, meshLevels, autoLods, lodDistances). This script takes them out of
those files and writes them into the .model files of the models they name.

    python tools/convert_lods.py <assets folder>             every plant in it
    python tools/convert_lods.py <assets folder> --check     only says what it would do

Where plants disagree about a model, the switch sizes most of them had win
(the more detailed of two that are as common; for grass, the middle of them),
and it has an impostor if any had one.
What a .model file says already stays.

tools/convert_biomes.py uses take() for the scenes that scripts write.
"""

import argparse
import collections
import glob
import json
import math
import os

OLD = ("lodThresholds", "lodMode", "autoLods", "impostor", "meshLevels", "lodDistances")
SWITCHES = [0.1, 0.035, 0.012]  # ModelSettings::lodSwitches
DISTANCES = [8.0, 25.0, 60.0]   # what GrassLayer::lodDistances was


def models_of(spec):
    """"a.gltf | b.gltf; c.gltf": the files whose settings count (the first of a ';' list)."""
    return [part.split(";")[0].strip() for part in spec.split("|") if part.strip()]


def take(kind, content, votes):
    """Removes the old settings from a plant's content ('foliage' or 'grass') and votes for its models."""
    old = {k: content.pop(k) for k in OLD if k in content}
    switches = old.get("lodThresholds", SWITCHES)
    if kind == "grass":
        # Metres, for clumps up to maxHeight tall: the size they have there in a 60 degree view.
        half = 0.5 * content.get("maxHeight", 1.0) * math.sqrt(3.0)
        switches = [round(half / d, 3) if d < 5000.0 else 0.0 for d in old.get("lodDistances", DISTANCES)]
    elif old.get("lodMode"):
        print(f"  a plant of {content.get('mesh')} changed levels by distance: it uses the model's sizes now")
        switches = SWITCHES
    for model in models_of(content.get("mesh", "")):
        votes[model].append({"kind": kind, "switches": tuple(switches), "impostor": bool(old.get("impostor")), "meshLevels": old.get("meshLevels", 3),
                             "autoLods": old.get("autoLods", 0), "said": bool(old)})
    return bool(old)


def new_votes():
    return collections.defaultdict(list)


def settle(votes):
    """One model's votes -> what its .model file gets (only what differs from the defaults)."""
    count = collections.Counter(v["switches"] for v in votes)
    switches = min(count, key=lambda s: (-count[s], s))
    if votes[0]["kind"] == "grass":
        switches = tuple(0.0 if min(s) <= 0.0 else round(math.exp(sum(map(math.log, s)) / len(s)), 3) for s in zip(*(v["switches"] for v in votes)))
    out = {}
    if list(switches) != SWITCHES:
        out["lodSwitches"] = list(switches)
    with_impostor = [v["meshLevels"] for v in votes if v["impostor"]]
    if with_impostor:
        out["impostor"] = True
        if max(with_impostor) != 3:
            out["meshLevels"] = max(with_impostor)
    lods = max(v["autoLods"] for v in votes)
    if lods:
        out["autoLods"] = lods
    return out


def write_models(assets, votes, check=False):
    """Adds what the votes say to the .model files, and returns how many changed."""
    changed = 0
    for model, each in sorted(votes.items()):
        if not any(v["said"] for v in each):
            continue
        if not os.path.exists(os.path.join(assets, model)):
            print(f"  {model}: no such model, its settings are dropped")
            continue
        path = os.path.join(assets, model + ".model")
        settings = {}
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                settings = json.load(f)
        new = {k: v for k, v in settle(each).items() if k not in settings}
        if not new:
            continue
        changed += 1
        if len({v["switches"] for v in each}) > 1 or len({v["impostor"] for v in each}) > 1:
            print(f"  {model}: its plants differed; now {json.dumps(new)}")
        if not check:
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write(json.dumps({**settings, **new}, indent=2, ensure_ascii=False) + "\n")
    return changed


def has_impostor(assets, mesh):
    """Does a model of this mesh field have an impostor?"""
    for model in models_of(mesh):
        try:
            with open(os.path.join(assets, model + ".model"), encoding="utf-8") as f:
                if json.load(f).get("impostor"):
                    return True
        except (OSError, ValueError):
            pass
    return False


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("assets", help="the assets folder")
    p.add_argument("--check", action="store_true", help="change nothing")
    args = p.parse_args()
    votes = new_votes()
    plants = 0
    for kind in ("foliage", "grass"):
        for path in sorted(glob.glob(os.path.join(args.assets, "**", "*." + kind), recursive=True)):
            with open(path, encoding="utf-8", newline="") as f:
                text = f.read()
            content = json.loads(text)
            if not take(kind, content, votes):
                continue
            plants += 1
            if not args.check:
                new = json.dumps(content, indent=2, ensure_ascii=False) + ("\n" if text.endswith("\n") else "")
                with open(path, "w", encoding="utf-8", newline="") as f:
                    f.write(new.replace("\n", "\r\n") if "\r\n" in text else new)
    models = write_models(args.assets, votes, args.check)
    print(f"{plants} plants, {models} models {'would change' if args.check else 'changed'}")


if __name__ == "__main__":
    main()
