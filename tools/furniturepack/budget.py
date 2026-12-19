"""Performance budget: furnish whole generated buildings (all floors) at several densities and extrapolate.

    FURNITURE_CITYGEN=... python tools/furniturepack/budget.py
Writes output/budget.json and docs/PERFORMANCE_BUDGET.md
"""
import json
import os
import random
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import roomlayout as L
import citygen_bridge as CB
import recipes as RC
import rooms as RM
import validate_pack as V

ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
# ASSUMED building mix of a 10,500-building city (the generator does not publish exact counts)
CITY_BUILDINGS = 10500
MIX = {"apartment": 0.34, "house": 0.20, "shop": 0.22, "office": 0.10, "tower": 0.02, "warehouse": 0.08,
       "hangar": 0.01, "hq": 0.015, "atc_tower": 0.015}
DENSITIES = (1.0, 0.5, 0.25, 0.0)
SEEDS = (1, 2, 3, 4, 5, 6)
INSTANCE_BYTES = 24            # one props.bin instance record (docs/WORLD_FORMAT.md)


def furnish_building(cat, kind, seed, density):
    solid, org, _ = CB.build_solid(kind, seed=seed)
    floors = RM.detect_floors(solid)
    vox = {v["name"]: v for v in cat.raw["variants"]}
    t0 = time.time()
    tot = dict(rooms=0, furnished=0, items=0, voxels=0, frags=0, mass=0.0, area=0.0, dyn=0, errors=0)
    for fi, fy in enumerate(floors):
        nxt = floors[fi + 1] if fi + 1 < len(floors) else None
        clear = (nxt - fy - 1) if nxt else min(40, solid.shape[0] - fy - 2)
        clear = max(8, min(clear, 48))
        rooms = RM.detect_rooms(solid, fy, clear=clear)
        RM.classify_rooms(kind, rooms, fi, random.Random(seed))
        for room in rooms:
            tot["rooms"] += 1
            if room.kind not in RC.RECIPES:
                continue
            ck = V.conv_keepouts(room)
            F = RC.furnish_room(cat, room.kind, room.w * 2, room.d * 2, room.clear * 2, ck,
                                seed=seed * 100 + fi, density=density)
            tot["furnished"] += 1
            tot["items"] += len(F.items)
            tot["area"] += room.area_m2
            for it in F.items:
                v = vox[it["template"]]
                tot["voxels"] += v["voxels"]
                tot["frags"] += v["est_fragments"]
                tot["mass"] += v["mass_ext_kg"]
                if cat.assets[it["asset"]]["default_instance_flags"] == 2:
                    tot["dyn"] += 1
    tot["secs"] = time.time() - t0
    tot["floors"] = len(floors)
    return tot


def main():
    cat = L.Catalog(os.path.join(HERE, "output", "catalog.json"))
    rows = {}
    for d in DENSITIES:
        for kind in MIX:
            acc = []
            for s in SEEDS:
                acc.append(furnish_building(cat, kind, s, d))
            keys = acc[0].keys()
            rows[(d, kind)] = {k: sum(a[k] for a in acc) / len(acc) for k in keys}
        print("density", d, "done")
    out = {"assumed_mix": MIX, "city_buildings": CITY_BUILDINGS, "per_building": {}, "city": {}}
    for d in DENSITIES:
        city = dict(items=0, voxels=0, frags=0, dyn=0, mass_t=0.0, instance_mb=0.0, secs=0.0)
        for kind, share in MIX.items():
            r = rows[(d, kind)]
            n = CITY_BUILDINGS * share
            out["per_building"].setdefault(str(d), {})[kind] = {k: round(v, 1) for k, v in r.items()}
            city["items"] += n * r["items"]
            city["voxels"] += n * r["voxels"]
            city["frags"] += n * r["frags"]
            city["dyn"] += n * r["dyn"]
            city["mass_t"] += n * r["mass"] / 1000.0
            city["secs"] += n * r["secs"]
        city["instance_mb"] = city["items"] * INSTANCE_BYTES / 1e6
        out["city"][str(d)] = {k: round(v, 1) for k, v in city.items()}
    tmpl = {m: os.path.getsize(os.path.join(HERE, "output", f"furniture_{m}.props.bin")) for m in ("ext", "base")}
    out["template_file_bytes"] = tmpl
    out["template_vox_dir_bytes"] = sum(os.path.getsize(os.path.join(HERE, "output", "vox", f))
                                        for f in os.listdir(os.path.join(HERE, "output", "vox")))
    json.dump(out, open(os.path.join(HERE, "output", "budget.json"), "w"), indent=1)
    return out


if __name__ == "__main__":
    o = main()
    for d, c in o["city"].items():
        print(d, c)
    print(o["template_file_bytes"])
