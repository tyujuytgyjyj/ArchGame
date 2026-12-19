"""Export compact data-driven runtime catalog (data/furniture/runtime_catalog.json)
and 90-building Python reference file (output/parity_ref_90.json) for C++ parity testing.
"""
import json, os, random, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)

import citygen_bridge as CB
import palette as PL
import rooms as RM

cat_path = os.path.join(HERE, "output", "catalog.json")
cat = json.load(open(cat_path))

assets_out = []
recipes = {}

def add_role(rt, role, aid):
    rec = recipes.setdefault(rt, {"anchors": [], "walls": [], "free": [], "stacks": [], "rugs": [], "lights": [], "decor": []})
    if aid not in rec[role]:
        rec[role].append(aid)

for a in cat["assets"]:
    pl = a["placement"]
    aid = a["id"]
    grp = a["group"]
    wall = pl["wall"]
    is_rug = ("rug" in aid or "mat" in aid or "carpet" in aid or grp == "rug")
    is_light = ("ceiling_light" in aid or wall == "ceiling")
    is_emissive = (is_light or "lamp" in aid or "tv" in aid or "monitor" in aid or "screen" in aid or "console" in aid)
    is_door_like = ("door" in aid and not is_rug)
    assets_out.append({
        "id": aid,
        "group": grp,
        "wall": wall,
        "against_wall": 1 if pl["against_wall"] else 0,
        "corner": 1 if pl["corner"] else 0,
        "clearance_vox": max(0, int(round(pl["clearance_front_cm"] / 6.25))),
        "min_room_m2": float(pl["min_room_m2"]),
        "provides_surface": 1 if pl["provides_surface"] else 0,
        "mount_height_vox": int(round(pl["mount_height_cm"] / 6.25)),
        "weight": float(pl["weight"]),
        "default_flags": int(a["default_instance_flags"]),
        "is_rug": 1 if is_rug else 0,
        "is_emissive": 1 if is_emissive else 0,
        "is_door": 1 if is_door_like else 0,
        "templates": a["templates"],
    })
    # Automatically assign to every declared room_type by placement role (100% data-driven)
    for rt in a["room_types"]:
        if is_rug:
            add_role(rt, "rugs", aid)
        elif is_light:
            add_role(rt, "lights", aid)
        elif wall == "wall_mount":
            add_role(rt, "decor", aid)
        elif pl["stack_on"] and ("floor" not in pl["stack_on"]):
            add_role(rt, "stacks", aid)
        elif pl["against_wall"] or wall in ("wall", "corner"):
            if pl["weight"] >= 1.2 or pl["provides_surface"]:
                add_role(rt, "anchors", aid)
            else:
                add_role(rt, "walls", aid)
        else:
            if pl["weight"] >= 1.5 and pl["provides_surface"]:
                add_role(rt, "anchors", aid)
            else:
                add_role(rt, "free", aid)

variants_out = []
for v in cat["variants"]:
    sv = v["size_vox"]
    variants_out.append({
        "template_id": int(v["template_id"]),
        "asset_id": v["asset_id"],
        "sx": int(sv["x_depth"]) * 2,
        "sy": int(sv["y_height"]) * 2,
        "sz": int(sv["z_width"]) * 2,
        "voxels": int(v["voxels"]) * 8,
        "mass_ext_kg": float(v["mass_ext_kg"]),
        "mass_base_kg": float(v["mass_base_kg"]),
        "mass_real_kg": float(v["mass_real_kg"]),
        "mass_scale_for_base": float(v["mass_scale_for_base"]),
        "surface_top_vox": int(v["surface_top_vox"] or 0) * 2,
    })

runtime = {
    "format": "archgame-furniture-runtime-1",
    "voxel_size_m": 0.0625,
    "assets": assets_out,
    "variants": variants_out,
    "recipes": recipes,
}
os.makedirs(os.path.join(ROOT, "data", "furniture"), exist_ok=True)
out_rt = os.path.join(ROOT, "data", "furniture", "runtime_catalog.json")
json.dump(runtime, open(out_rt, "w"), separators=(",", ":"))
print(f"Wrote {out_rt}: {len(assets_out)} assets, {len(variants_out)} variants, {len(recipes)} room recipes ({os.path.getsize(out_rt)/1024:.1f} KB)")
for k, v in sorted(recipes.items()):
    tot = sum(len(x) for x in v.values())
    print(f"  {k:18s}: total={tot:2d}  anchors={len(v['anchors'])} walls={len(v['walls'])} free={len(v['free'])} stacks={len(v['stacks'])} rugs={len(v['rugs'])} lights={len(v['lights'])} decor={len(v['decor'])}")

# Export 90 real citygen buildings (9 types x 10 seeds) for C++ parity test
btypes = ["apartment", "house", "shop", "office", "tower", "warehouse", "hangar", "hq", "atc_tower"]
ref = []
for bt in btypes:
    for seed in range(10):
        solid, origin, fl_count = CB.build_solid(bt, seed=1000 + seed)
        floors = RM.detect_floors(solid)
        if not floors:
            continue
        fy = floors[0]
        clear = (floors[1] - floors[0] - 1) if len(floors) > 1 else min(16, solid.shape[0] - fy - 1)
        clear = max(8, clear)
        rms = RM.detect_rooms(solid, fy, clear=clear)
        RM.classify_rooms(bt, rms, 0, random.Random(1000 + seed))
        top = min(solid.shape[0], fy + clear)
        walk = (solid[fy - 1] & ~solid[fy:top].any(axis=0)).astype("uint8")
        sv, su = walk.shape
        ref.append({
            "kind": bt,
            "seed": 1000 + seed,
            "fy": int(fy),
            "clear": int(clear),
            "sv": int(sv),
            "su": int(su),
            "walk_hex": walk.tobytes().hex(),
            "rooms": [
                {
                    "u0": r.u0, "v0": r.v0, "u1": r.u1, "v1": r.v1,
                    "kind": r.kind, "corridor": 1 if r.corridor else 0,
                    "doors": r.doors,
                }
                for r in rms
            ],
        })
ref_path = os.path.join(HERE, "output", "parity_ref_90.json")
json.dump({"count": len(ref), "buildings": ref}, open(ref_path, "w"), separators=(",", ":"))
print(f"Wrote {ref_path}: {len(ref)} real citygen buildings ({os.path.getsize(ref_path)/1024:.1f} KB)")
