"""Layout checks + ready-made room presets (group layouts) generated with the recipes.

    python tools/furniturepack/presets.py        -> writes output/presets.json and prints the check results
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import roomlayout as L
import recipes as RC

DOOR_W = 8          # 1.0 m in 12.5 cm voxels
DOOR_KEEP = 8       # keep 1.0 m free in front of every door


# ------------------------------------------------------------------ checks ----
def door_keepouts(rx, rz, doors):
    """doors: list of (side, offset) -> keepout rects (12.5 cm voxels, room-local)."""
    out = []
    for side, off in doors:
        if side == "W":
            out.append((0, off, DOOR_KEEP, off + DOOR_W))
        elif side == "E":
            out.append((rx - DOOR_KEEP, off, rx, off + DOOR_W))
        elif side == "N":
            out.append((off, 0, off + DOOR_W, DOOR_KEEP))
        else:
            out.append((off, rz - DOOR_KEEP, off + DOOR_W, rz))
    return out


def check_layout(F, keepouts, min_passage=5, doors=True):
    """Return dict(errors=[...], walkable_pct=..., doors_connected=bool)."""
    errs = []
    rx, rz, clear = F.rx, F.rz, F.clear
    boxes = F.boxes
    for b in boxes:
        x0, z0, x1, z1, y0, y1, i = b
        it = F.items[i]
        if x0 < 0 or z0 < 0 or x1 > rx or z1 > rz:
            errs.append(f"outside room: {it['asset']} {b[:4]}")
        if y1 > clear:
            errs.append(f"taller than ceiling: {it['asset']} y1={y1} clear={clear}")
    for a in range(len(boxes)):
        for c in range(a + 1, len(boxes)):
            A, B = boxes[a], boxes[c]
            if A[0] < B[2] and B[0] < A[2] and A[1] < B[3] and B[1] < A[3] and A[4] < B[5] and B[4] < A[5]:
                errs.append(f"overlap: {F.items[A[6]]['asset']} / {F.items[B[6]]['asset']}")
    for b in boxes:
        if b[4] >= 18:
            continue
        for k in keepouts:
            if b[0] < k[2] and k[0] < b[2] and b[1] < k[3] and k[1] < b[3]:
                errs.append(f"door blocked by {F.items[b[6]]['asset']}")
    ok, pct, probs = F.connected(keepouts, min_passage)
    errs += probs
    return dict(errors=errs, walkable_pct=pct, doors_connected=ok, n_items=len(F.items))


# ----------------------------------------------------------------- presets ----
# name, room type, width m (x), depth m (z), doors [(side, offset_vox)], seed, density
PRESETS = [
    ("living_room_small", "living_room", 4.0, 4.5, [("S", 6)], 11, 0.8),
    ("living_room_large", "living_room", 6.5, 5.5, [("S", 10), ("E", 8)], 12, 1.0),
    ("bedroom_single", "bedroom", 3.0, 3.5, [("S", 4)], 13, 0.7),
    ("bedroom_double", "bedroom", 4.0, 4.0, [("S", 6)], 14, 0.9),
    ("bedroom_master", "bedroom", 5.0, 4.5, [("E", 6)], 15, 1.0),
    ("kitchen_small", "kitchen", 3.0, 4.0, [("S", 4)], 16, 0.8),
    ("kitchen_dining", "kitchen", 5.0, 5.0, [("S", 12)], 17, 1.0),
    ("bathroom_small", "bathroom", 2.0, 2.5, [("S", 4)], 18, 0.8),
    ("bathroom_large", "bathroom", 3.0, 3.0, [("S", 8)], 19, 1.0),
    ("office_open_small", "office_open", 8.0, 6.0, [("S", 8)], 21, 0.35),
    ("office_open_large", "office_open", 12.0, 8.0, [("S", 10), ("E", 30)], 22, 0.6),
    ("office_private", "office_private", 4.0, 4.0, [("S", 8)], 23, 1.0),
    ("meeting_room_8", "meeting_room", 7.0, 5.0, [("S", 12)], 24, 1.0),
    ("lobby", "lobby", 8.0, 7.0, [("S", 24), ("E", 20)], 25, 1.0),
    ("server_room", "server_room", 4.5, 4.0, [("S", 6)], 26, 1.0),
    ("break_room", "break_room", 4.0, 4.0, [("S", 6)], 27, 1.0),
    ("storage_room", "storage", 4.0, 3.5, [("S", 6)], 28, 0.8),
    ("shop_aisle_grocery", "shop_floor", 12.0, 9.0, [("S", 40)], 31, 0.9),
    ("shop_aisle_clothes", "shop_floor", 10.0, 8.0, [("S", 30)], 33, 0.9),
    ("warehouse_rack_row", "warehouse_floor", 20.0, 14.0, [("S", 60), ("E", 20)], 41, 0.35),
    ("hangar_workshop", "hangar_floor", 24.0, 16.0, [("S", 80)], 42, 0.5),
    ("control_room", "control_room", 8.0, 7.0, [("S", 10)], 51, 0.8),
    ("briefing_room", "briefing_room", 6.0, 5.0, [("S", 10)], 52, 0.8),
    ("barracks_8_beds", "barracks", 8.0, 6.0, [("S", 10)], 53, 0.6),
    ("locker_room", "locker_room", 5.0, 4.0, [("S", 8)], 54, 0.8),
    ("corridor_short", "corridor", 6.0, 1.5, [("S", 4), ("N", 28)], 55, 0.8),
]
CLEAR = {"living_room": 22, "bedroom": 22, "kitchen": 22, "bathroom": 22, "office_open": 26, "office_private": 26,
         "meeting_room": 26, "lobby": 30, "server_room": 26, "break_room": 26, "storage": 26, "shop_floor": 22,
         "warehouse_floor": 60, "hangar_floor": 80, "control_room": 30, "briefing_room": 30, "barracks": 30,
         "locker_room": 30, "workshop": 40, "corridor": 22}


def door_placement(rx, rz, side, off, name="door_wood_panel_v0"):
    """Door template (8 wide, 2 deep) placed in the wall line just outside the room rectangle."""
    if side == "W":
        return dict(asset="door_wood_panel", template=name, x=-2, z=off, ex=2, ez=DOOR_W, yaw=0, y=0, kind="door")
    if side == "E":
        return dict(asset="door_wood_panel", template=name, x=rx, z=off, ex=2, ez=DOOR_W, yaw=180, y=0, kind="door")
    if side == "N":
        return dict(asset="door_wood_panel", template=name, x=off, z=-2, ex=DOOR_W, ez=2, yaw=270, y=0, kind="door")
    return dict(asset="door_wood_panel", template=name, x=off, z=rz, ex=DOOR_W, ez=2, yaw=90, y=0, kind="door")


def make_preset(cat, spec):
    name, rt, wm, dm, doors, seed, dens = spec
    rx, rz = int(round(wm / 0.125)), int(round(dm / 0.125))
    keep = door_keepouts(rx, rz, doors)
    F = RC.furnish_room(cat, rt, rx, rz, CLEAR[rt], keepouts=keep, seed=seed, density=dens)
    res = check_layout(F, keep)
    return F, keep, res


def preset_json(cat, spec, F, keep, res):
    name, rt, wm, dm, doors, seed, dens = spec
    rx, rz = F.rx, F.rz
    items = []
    for i, it in enumerate(F.items):
        items.append({
            "asset": it["asset"], "template": it["template"], "kind": it["kind"],
            "pos_vox": [it["x"], it["z"]], "footprint_vox": [it["ex"], it["ez"]], "yaw_deg": it["yaw"],
            "y_vox": it["y"], "parent": it["parent"],
            "pivot_m": [round((it["x"] + it["ex"] / 2.0) * 0.125, 3), round((it["z"] + it["ez"] / 2.0) * 0.125, 3)],
            "pivot_y_m": round(it["y"] * 0.125, 3),
        })
    dpl = [door_placement(rx, rz, s, o) for s, o in doors]
    return {
        "name": name, "room_type": rt, "size_m": [wm, dm], "size_vox": [rx, rz], "clear_vox": F.clear,
        "doors": [{"side": s, "offset_vox": o, "width_vox": DOOR_W} for s, o in doors],
        "door_placements": [{"asset": d["asset"], "template": d["template"], "pos_vox": [d["x"], d["z"]],
                             "yaw_deg": d["yaw"]} for d in dpl],
        "seed": seed, "density": dens, "items": items,
        "stats": {"items": len(items), "checks": res},
    }


def build_presets(catalog_path, out_path):
    cat = L.Catalog(catalog_path)
    out, report = [], []
    for spec in PRESETS:
        F, keep, res = make_preset(cat, spec)
        out.append(preset_json(cat, spec, F, keep, res))
        report.append((spec[0], res))
    json.dump({"format": "furniturepack-presets-1", "units": "12.5 cm voxels, room-local, X right / Z down",
               "yaw_convention": "engine yaw: template +x -> (cos yaw, -sin yaw)", "presets": out},
              open(out_path, "w"), indent=1)
    return report


if __name__ == "__main__":
    rep = build_presets(os.path.join(HERE, "output", "catalog.json"), os.path.join(HERE, "output", "presets.json"))
    for n, r in rep:
        print(f"{n:24s} items={r['n_items']:3d} walk={r['walkable_pct']:5.1f}% doors_ok={r['doors_connected']} errors={r['errors'][:3]}")
