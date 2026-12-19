"""Automated validation. Writes output/validation.json and docs/VALIDATION_REPORT.md.

    FURNITURE_CITYGEN=/path/to/tools/citygen python tools/furniturepack/validate_pack.py [--quick]
"""
import argparse
import json
import os
import random
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np

import analysis as AN
import assets_all
import citygen_bridge as CB
import export as EX
import roomlayout as L
import palette as PL
import presets as PR
import recipes as RC
import registry as RG
import rooms as RM

ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
# clear height (m) of the lowest storey of each building type, from citygen floor heights minus the slab
CLEAR_M = {"apartment": 2.75, "house": 2.75, "shop": 2.75, "office": 3.25, "tower": 3.75, "hq": 3.75,
           "atc_tower": 3.75, "warehouse": 10.0, "hangar": 12.0}
MASS_BAND = (0.35, 2.6)


def check_assets():
    fails, warns, rows = [], [], []
    names = set()
    for aid in RG.ORDER:
        sp = RG.ASSETS[aid]
        ceiling = min(CLEAR_M[b] for b in sp.bt)
        for k in range(len(RG.variants_of(sp))):
            b = RG.build(sp, k)
            a = b.a
            sy, sz, sx = a.shape
            D, H, W = b.declared
            tag = b.name
            if tag in names or len(tag) > 31 or not tag.isascii():
                fails.append(f"{tag}: bad/duplicate name")
            names.add(tag)
            if sx > D or sy > H or sz > W:
                fails.append(f"{tag}: exceeds declared box {(sx, sy, sz)} > {(D, H, W)}")
            if sx < D - 2 or sy < H - 2 or sz < W - 2:
                warns.append(f"{tag}: smaller than declared box {(sx, sy, sz)} vs {(D, H, W)}")
            if a.max() > PL.EXTRA_LAST:
                fails.append(f"{tag}: palette index {a.max()} outside reserved block")
            if (PL.LUT_BASE[a][a > 0] == 0).any() or PL.LUT_BASE[a].max() >= PL.BASE_COUNT:
                fails.append(f"{tag}: base remap invalid")
            if b.pivot != (sx / 2.0, sz / 2.0):
                fails.append(f"{tag}: pivot not footprint centre")
            if a.shape[0] < 1 or not np.any(a[0]) and sp.wall not in ("wall_mount", "ceiling"):
                warns.append(f"{tag}: nothing touches the floor (y=0)")
            if len(AN.component_sizes(a)) != 1:
                fails.append(f"{tag}: not a single connected body")
            hm = sy * 0.125 + sp.mount_y_cm / 100.0
            if sp.wall != "ceiling" and hm > ceiling + 1e-6:
                fails.append(f"{tag}: top at {hm:.2f} m exceeds ceiling {ceiling} m")
            if sp.wall != "ceiling" and sp.mount_y_cm == 0 and sy * 0.125 > 2.6 and min(CLEAR_M[x] for x in sp.bt) < 5:
                fails.append(f"{tag}: taller than 2.6 m")
            e = EX.entry(b, 0)
            r = e["mass_ext_kg"] / max(1e-6, e["mass_real_kg"])
            if not (MASS_BAND[0] <= r <= MASS_BAND[1]):
                fails.append(f"{tag}: ext mass {e['mass_ext_kg']} kg vs real {e['mass_real_kg']} kg (x{r:.2f})")
            if e["voxels"] >= 40 and e["est_fragments"] < 2:
                fails.append(f"{tag}: breaks as one rigid block")
            if e["voxels"] >= 30 and e["tiny_voxels"] > 0.10 * e["voxels"]:
                fails.append(f"{tag}: {e['tiny_voxels']} voxels would become dust")
            rows.append(dict(name=tag, ratio=r, voxels=e["voxels"], frags=e["est_fragments"]))
    return fails, warns, rows


def check_files():
    errs = []
    cat = json.load(open(os.path.join(HERE, "output", "catalog.json")))
    names = cat["template_order"]
    for mode in ("ext", "base"):
        t = EX.read_acpr(os.path.join(HERE, "output", f"furniture_{mode}.props.bin"))
        if [x["name"] for x in t] != names:
            errs.append(f"{mode}: template order mismatch")
        for x, v in zip(t, cat["variants"]):
            if x["solid"] != v["voxels"] or int((x["a"] > 0).sum()) != v["voxels"]:
                errs.append(f"{mode}: {x['name']} voxel count mismatch")
            if x["vsize"] != 0.125:
                errs.append(f"{mode}: {x['name']} voxel size")
            if mode == "base" and x["a"].max() >= PL.BASE_COUNT:
                errs.append(f"base: {x['name']} uses palette index >= 208")
            if mode == "ext" and x["a"].max() > PL.EXTRA_LAST:
                errs.append(f"ext: {x['name']} palette out of range")
    for v in cat["variants"][::17]:
        n = EX.read_vox_count(os.path.join(HERE, "output", "vox", v["name"] + ".vox"))
        if n != v["voxels"]:
            errs.append(f"vox {v['name']}: {n} != {v['voxels']}")
    return errs


def check_presets():
    p = json.load(open(os.path.join(HERE, "output", "presets.json")))
    errs = []
    for x in p["presets"]:
        r = x["stats"]["checks"]
        if r["errors"] or not r["doors_connected"]:
            errs.append(f"{x['name']}: {r['errors'][:3]}")
    return errs, len(p["presets"])


def conv_keepouts(room):
    out = []
    for (u0, v0, u1, v1) in room.keepouts(depth=4):
        out.append(((u0 - room.u0) * 2, (v0 - room.v0) * 2, (u1 - room.u0) * 2, (v1 - room.v0) * 2))
    return out


def check_buildings(cat, seeds=(1, 2), max_floors=2, max_rooms=14, density=1.0):
    """Furnish every detected room of real generated buildings and check the result."""
    results = []
    for kind in CB.SAMPLE:
        for seed in seeds:
            t0 = time.time()
            solid, org, _ = CB.build_solid(kind, seed=seed)
            floors = RM.detect_floors(solid)
            rec = dict(kind=kind, seed=seed, floors=len(floors), rooms=0, furnished=0, items=0, errors=[],
                       voxels=0, frags=0, mass=0.0, room_area=0.0, by_type={})
            vox = {v["name"]: (v["voxels"], v["est_fragments"], v["mass_ext_kg"]) for v in cat.raw["variants"]}
            for fi, fy in enumerate(floors[:max_floors]):
                nxt = floors[fi + 1] if fi + 1 < len(floors) else None
                clear = (nxt - fy - 1) if nxt else min(40, solid.shape[0] - fy - 2)      # clear height between slabs
                clear = max(8, min(clear, 48))
                rooms = RM.detect_rooms(solid, fy, clear=clear)
                RM.classify_rooms(kind, rooms, fi, random.Random(seed))
                rooms.sort(key=lambda r: -r.area_m2)
                for room in rooms[:max_rooms]:
                    rec["rooms"] += 1
                    if room.kind not in RC.RECIPES:
                        continue
                    rx, rz = room.w * 2, room.d * 2
                    ck = conv_keepouts(room)
                    F = RC.furnish_room(cat, room.kind, rx, rz, room.clear * 2, ck, seed=seed * 100 + fi, density=density)
                    res = PR.check_layout(F, ck, doors=False)
                    rec["furnished"] += 1
                    rec["items"] += len(F.items)
                    rec["room_area"] += room.area_m2
                    v = sum(vox[i["template"]][0] for i in F.items)
                    f = sum(vox[i["template"]][1] for i in F.items)
                    m = sum(vox[i["template"]][2] for i in F.items)
                    rec["voxels"] += v
                    rec["frags"] += f
                    rec["mass"] += m
                    bt = rec["by_type"].setdefault(room.kind, dict(rooms=0, voxels=0, frags=0, items=0, area=0.0))
                    bt["rooms"] += 1; bt["voxels"] += v; bt["frags"] += f; bt["items"] += len(F.items); bt["area"] += room.area_m2
                    for e in res["errors"]:
                        rec["errors"].append(f"{room.kind} {room.w}x{room.d} seed{seed} f{fi}: {e}")
            rec["secs"] = round(time.time() - t0, 1)
            results.append(rec)
            print(f"  {kind:10s} seed {seed}: floors={rec['floors']} rooms={rec['rooms']} furnished={rec['furnished']} "
                  f"items={rec['items']} voxels={rec['voxels']} errors={len(rec['errors'])} ({rec['secs']}s)")
    return results


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--quick", action="store_true")
    a = ap.parse_args()
    out = {}
    print("assets...")
    fails, warns, rows = check_assets()
    out["assets"] = dict(variants=len(rows), failures=fails, warnings=warns[:60], n_warnings=len(warns))
    print(f"  {len(rows)} variants, {len(fails)} failures, {len(warns)} warnings")
    print("files...")
    ferr = check_files()
    out["files"] = dict(errors=ferr)
    print(f"  {len(ferr)} errors")
    print("presets...")
    perr, npre = check_presets()
    out["presets"] = dict(count=npre, errors=perr)
    print(f"  {npre} presets, {len(perr)} with problems")
    if CB.available() and not a.quick:
        print("real buildings (citygen)...")
        cat = L.Catalog(os.path.join(HERE, "output", "catalog.json"))
        res = check_buildings(cat)
        out["buildings"] = res
        print("stress run: 8 more seeds per type, up to 4 floors, 30 rooms per floor...")
        st = check_buildings(cat, seeds=(3, 4, 5, 6, 7, 8, 9, 10), max_floors=4, max_rooms=30)
        out["stress"] = dict(buildings=len(st), rooms=sum(r["furnished"] for r in st), items=sum(r["items"] for r in st),
                             problems=[e for r in st for e in r["errors"]][:50], n_problems=sum(len(r["errors"]) for r in st))
    else:
        out["buildings"] = None
        print("citygen not available or --quick: building check skipped")
    json.dump(out, open(os.path.join(HERE, "output", "validation.json"), "w"), indent=1, default=float)
    bad = len(fails) + len(ferr) + len(perr) + (sum(len(r["errors"]) for r in out["buildings"]) if out["buildings"] else 0)
    bad += out["stress"]["n_problems"] if out.get("stress") else 0
    print("TOTAL PROBLEMS:", bad)
    return bad


if __name__ == "__main__":
    sys.exit(1 if main() else 0)
