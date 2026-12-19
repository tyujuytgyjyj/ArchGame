"""Room recipes: how each room type is furnished by layout.Furnisher.

furnish_room(cat, room_type, rx, rz, clear, keepouts, seed, density) -> Furnisher with .items
density in [0, 1] scales optional content (decor, extra seating, duplicates); 0 keeps only the essentials.
"""
import random

from roomlayout import Furnisher, WALL_YAW

M2 = 0.125 * 0.125


def _area(F):
    return F.rx * F.rz * M2


def _maybe(F, d, p=1.0):
    return F.rng.random() < p * (0.35 + 0.65 * d)


def _front(yaw):
    return {0: (1, 0), 90: (0, -1), 180: (-1, 0), 270: (0, 1)}[yaw]


def chair_for(F, desk, chair_ids, k=None):
    """Chair in front of a desk (desk front = +x of the desk template), facing it."""
    t = F.items[desk]
    fx, fz = _front(t["yaw"])
    cyaw = (t["yaw"] + 180) % 360
    v = F.cat.pick(F.rng.choice(chair_ids), F.rng, k)
    ex, ez = F.extent(v, cyaw)
    cx, cz = t["x"] + t["ex"] / 2.0, t["z"] + t["ez"] / 2.0
    cx += fx * (t["ex"] / 2.0 + ex / 2.0)
    cz += fz * (t["ez"] / 2.0 + ez / 2.0)
    x, z = int(round(cx - ex / 2.0)), int(round(cz - ez / 2.0))
    return F.add_at(v["asset_id"], x, z, cyaw, k=v["variant"], tucked_into=desk)


def beside(F, anchor, aid, side=-1, gap=0):
    """Place aid next to anchor along the wall the anchor is against (same yaw)."""
    t = F.items[anchor]
    v = F.cat.pick(aid, F.rng)
    ex, ez = F.extent(v, t["yaw"])
    if t["yaw"] in (0, 180):
        z = t["z"] - ez - gap if side < 0 else t["z"] + t["ez"] + gap
        x = t["x"] if t["yaw"] == 0 else t["x"] + t["ex"] - ex
    else:
        x = t["x"] - ex - gap if side < 0 else t["x"] + t["ex"] + gap
        z = t["z"] if t["yaw"] == 270 else t["z"] + t["ez"] - ez
    return F.add_at(aid, x, z, t["yaw"], k=v["variant"])


def fill_wall(F, aids, wall, max_n=12, start=0, gap=0):
    """Fill a wall left to right with items from aids (random per slot)."""
    yaw = WALL_YAW[wall]
    pos = start
    n = 0
    placed = []
    L = F.rz if wall in "WE" else F.rx
    while n < max_n and pos < L:
        aid = F.rng.choice(aids)
        v = F.cat.pick(aid, F.rng)
        ex, ez = F.extent(v, yaw)
        along = ez if wall in "WE" else ex
        if pos + along > L:
            break
        if wall == "W":
            x, z = 0, pos
        elif wall == "E":
            x, z = F.rx - ex, pos
        elif wall == "N":
            x, z = pos, 0
        else:
            x, z = pos, F.rz - ez
        i = F.add_at(aid, x, z, yaw, k=v["variant"])
        if i is None:
            pos += 1
            continue
        F.items[i]["_wall"] = wall
        placed.append(i)
        pos += along + gap
        n += 1
    return placed


def _orient(F):
    """Rows run along the longer room axis. Returns (orient, U, V) where U = axis rows are stacked along."""
    return ("z", F.rx, F.rz) if F.rx <= F.rz else ("x", F.rz, F.rx)


def _place_unit(F, orient, aid, u0, v0, front_plus_u, k=None):
    """Place aid whose front faces +u (or -u) with its min corner at unit coords (u0, v0)."""
    v = F.cat.pick(aid, F.rng, k)
    if orient == "z":
        yaw = 0 if front_plus_u else 180
        x, z = u0, v0
    else:
        yaw = 270 if front_plus_u else 90
        x, z = v0, u0
    return F.add_at(aid, x, z, yaw, k=v["variant"])


def _unit_ext(F, orient, aid, k=0):
    v = F.cat.var[aid][k % len(F.cat.var[aid])]
    sx, sz = v["size_vox"]["x_depth"], v["size_vox"]["z_width"]
    return (sx, sz)          # (depth along u, width along v)


# ------------------------------------------------------------------- homes ----
def living_room(F, d):
    a, rng = _area(F), F.rng
    tv = F.add_wall("tv_stand_tv_55" if a >= 18 else "tv_stand_tv_32")
    if tv is not None:
        F.items[tv]["_w"] = 1
    sofa = F.add_wall(rng.choice(["sofa_3seat", "sofa_2seat"]) if a >= 14 else "sofa_loveseat",
                      opposite=tv) or F.add_wall("sofa_2seat")
    if sofa is not None:
        s = F.items[sofa]
        cx, cz = s["x"] + s["ex"] / 2.0, s["z"] + s["ez"] / 2.0
        fx, fz = _front(s["yaw"])
        ctr = (cx + fx * 12, cz + fz * 12)
        ct = F.add_free(rng.choice(["coffee_table", "coffee_table_round"]), near_xz=ctr, margin=3)
        if ct is not None:
            t = F.items[ct]
            F.add_at("rug_rect_s", t["x"] + t["ex"] // 2 - 8, t["z"] + t["ez"] // 2 - 6, 0, layer=True) if _maybe(F, d) else None
        if _maybe(F, d, 0.8):
            side = beside(F, sofa, "side_table", side=rng.choice((-1, 1)))
            if side is not None and _maybe(F, d):
                F.add_on("table_lamp", side)
    for _ in range(1 if a < 22 else 2):
        if _maybe(F, d, 0.8):
            F.add_free(rng.choice(["armchair", "armchair_wing"]), near_xz=(F.rx / 2, F.rz / 2), margin=4)
    for _ in range(rng.randint(1, 2)):
        if _maybe(F, d, 0.9):
            F.add_wall(rng.choice(["bookshelf_tall", "bookshelf_wide", "bookshelf_low"]))
    if a >= 26:
        t = F.add_free("dining_table_6" if a >= 34 else "dining_table_4", margin=8)
        if t is not None:
            F.around(t, ["dining_chair", "dining_chair_padded"])
    for aid in ("floor_lamp", "plant_large" if a >= 20 else "plant_medium", "plant_small"):
        if _maybe(F, d, 0.8):
            F.add_wall(aid, corner=True) or F.add_wall(aid)
    _decor(F, d, pics=(1, 3))


def bedroom(F, d):
    a, rng = _area(F), F.rng
    bid = "bed_single" if a < 9 else ("bed_double" if a < 14 else rng.choice(["bed_double", "bed_king"]))
    bed = F.add_wall(bid)
    if bed is None:
        bed = F.add_wall("bed_single")
    if bed is not None:
        for side in (-1, 1):
            if side == 1 and a < 8 and rng.random() < 0.6:
                continue
            n = beside(F, bed, "nightstand", side=side)
            if n is not None and _maybe(F, d, 0.9):
                F.add_on("table_lamp", n)
        b = F.items[bed]
        fx, fz = _front(b["yaw"])
        if _maybe(F, d, 0.6):
            F.add_at("rug_rect_s", int(b["x"] + b["ex"] / 2 + fx * (b["ex"] / 2 + 3) - 8), int(b["z"] + b["ez"] / 2 + fz * (b["ez"] / 2 + 3) - 6), 0, layer=True)
    F.add_wall("wardrobe_3door" if a >= 12 else "wardrobe_2door")
    if a >= 9 and _maybe(F, d, 0.9):
        F.add_wall(rng.choice(["dresser_6", "dresser_low", "dresser_tall"]))
    if a >= 14:
        desk = F.add_wall("desk_home")
        if desk is not None:
            chair_for(F, desk, ["office_chair_basic", "visitor_chair"])
    if _maybe(F, d, 0.5):
        F.add_wall(rng.choice(["mirror_standing", "chest_trunk"]))
    if a >= 16 and _maybe(F, d, 0.7):
        F.add_free("armchair", near_xz=(F.rx / 2, F.rz / 2), margin=3)
    if _maybe(F, d, 0.6):
        F.add_wall("plant_medium", corner=True)
    if _maybe(F, d, 0.5):
        F.add_wall("laundry_basket")
    _decor(F, d, pics=(1, 2))


def kitchen_run(F, d, wall=None):
    rng = F.rng
    walls = [wall] if wall else sorted("WSEN", key=lambda w: -(F.rz if w in "WE" else F.rx) + rng.random())
    placed = []
    for w in walls:
        placed = _try_run(F, w)
        if len(placed) >= 3:
            break
        for i in sorted(placed, reverse=True):
            _undo(F, i)
    return placed


def _undo(F, i):
    F.items[i]["_dead"] = True
    F.boxes = [b for b in F.boxes if b[6] != i]
    F.reserved = [r for r in F.reserved if r[4] != i]


def _try_run(F, w):
    seq = ["fridge_tall", "counter_drawers_60", "counter_stove_60", "counter_base_60", "counter_sink_120",
           "dishwasher", "counter_base_90", "counter_base_60", "counter_base_90"]
    if F.rng.random() < 0.5:
        seq = seq[::-1]
    yaw = WALL_YAW[w]
    L = F.rz if w in "WE" else F.rx
    pos = 0
    out = []
    for aid in seq:
        v = F.cat.pick(aid, F.rng)
        ex, ez = F.extent(v, yaw)
        along = ez if w in "WE" else ex
        if pos + along > L:
            continue
        x = (0 if w == "W" else F.rx - ex) if w in "WE" else pos
        z = pos if w in "WE" else (0 if w == "N" else F.rz - ez)
        i = F.add_at(aid, x, z, yaw, k=v["variant"])
        if i is None:
            pos += 1
            continue
        F.items[i]["_wall"] = w
        out.append(i)
        pos += along
    return out


def kitchen(F, d):
    a, rng = _area(F), F.rng
    run = kitchen_run(F, d)
    counters = []
    for i in run:
        it = F.items[i]
        aid = it["asset"]
        if aid.startswith("counter_") or aid == "dishwasher":
            counters.append(i)
        if aid == "counter_stove_60":
            _wall_over(F, i, "range_hood")
        elif aid.startswith("counter_") and _maybe(F, d, 0.9):
            wide = max(it["ex"], it["ez"]) >= 9
            _wall_over(F, i, "cabinet_wall_120" if wide else "cabinet_wall_60")
    tops = [i for i in run if F.items[i]["asset"] in ("counter_base_60", "counter_base_90", "counter_base_120", "counter_drawers_60")]
    if tops and _maybe(F, d, 0.9):
        F.add_on("microwave", rng.choice(tops))
    if a >= 12:
        t = F.add_free("dining_table_4", margin=8)
        if t is not None:
            F.around(t, ["dining_chair", "dining_chair_padded"], per_side=2)
    elif a >= 8:
        t = F.add_free("kitchen_table", margin=6)
        if t is not None:
            F.around(t, ["dining_chair"], per_side=2)
    if a >= 22 and _maybe(F, d, 0.8):
        F.add_free("kitchen_island", margin=10)
    if a >= 7 and _maybe(F, d, 0.7):
        F.add_wall(rng.choice(["washing_machine", "dryer"]))
    if _maybe(F, d, 0.9):
        F.add_wall("bin_recycling") or F.add_wall("bin_small")
    _decor(F, d, pics=(0, 1))


def _wall_over(F, i, aid):
    t = F.items[i]
    spec = F.cat.assets[aid]
    v = F.cat.pick(aid, F.rng)
    y0 = int(round(spec["placement"]["mount_height_cm"] / 12.5))
    yaw = t["yaw"]
    ex, ez = F.extent(v, yaw)
    if yaw in (0, 180):
        x = t["x"] if yaw == 0 else t["x"] + t["ex"] - ex
        z = t["z"] + max(0, (t["ez"] - ez) // 2)
    else:
        z = t["z"] if yaw == 270 else t["z"] + t["ez"] - ez
        x = t["x"] + max(0, (t["ex"] - ex) // 2)
    if y0 + v["height_vox"] <= F.clear and F.free_box(x, z, x + ex, z + ez, y0, y0 + v["height_vox"], floor_item=False):
        j = F._commit(aid, v, x, z, yaw, y0, "wall")
        F.items[j]["_wall"] = t.get("_wall")
        return j
    return None


def bathroom(F, d):
    a, rng = _area(F), F.rng
    F.add_wall("toilet", corner=False)
    sink = F.add_wall("vanity_sink_75" if a >= 4 else "sink_pedestal", prefer_door=False)
    if sink is not None:
        s = F.items[sink]
        spec = F.cat.assets["mirror_bath"]
        v = F.cat.pick("mirror_bath", rng)
        y0 = int(round(spec["placement"]["mount_height_cm"] / 12.5))
        ex, ez = F.extent(v, s["yaw"])
        if s["yaw"] in (0, 180):
            x = s["x"] if s["yaw"] == 0 else s["x"] + s["ex"] - ex
            z = s["z"] + max(0, (s["ez"] - ez) // 2)
        else:
            z = s["z"] if s["yaw"] == 270 else s["z"] + s["ez"] - ez
            x = s["x"] + max(0, (s["ex"] - ex) // 2)
        if F.free_box(x, z, x + ex, z + ez, y0, y0 + v["height_vox"], floor_item=False):
            F._commit("mirror_bath", v, x, z, s["yaw"], y0, "wall")
    if a >= 5.5:
        F.add_wall("bathtub") or F.add_wall("shower_cabin", corner=True)
    elif a >= 3.5:
        F.add_wall("shower_cabin", corner=True)
    if a >= 7:
        F.add_wall("washing_machine")
    if _maybe(F, d, 0.8):
        F.add_wallmount("towel_rack")
    if _maybe(F, d, 0.7):
        F.add_wall("laundry_basket")
    if _maybe(F, d, 0.8):
        F.add_wall("bin_small")
    if a >= 4 and _maybe(F, d, 0.5):
        F.add_wallmount("bathroom_cabinet")
    F.lights("ceiling_light_pendant", pitch=40)


# ------------------------------------------------------------------ offices ---
def desk_blocks(F, d, desk_ids, chair_ids, max_units=None, margin_u=8, margin_v=5, aisle=10):
    orient, U, V = _orient(F)
    D0, W0 = _unit_ext(F, orient, desk_ids[0], 0)
    cd = 5
    block_u = 2 * (D0 + cd)
    placed = 0
    u = margin_u
    while u + block_u <= U - margin_u + 0 and (max_units is None or placed < max_units):
        v0 = margin_v
        while v0 + W0 <= V - margin_v and (max_units is None or placed < max_units):
            m = u + D0 + cd
            for front_plus_u, du in ((False, m - D0), (True, m)):
                aid = F.rng.choice(desk_ids)
                i = _place_unit(F, orient, aid, du, v0, front_plus_u)
                if i is not None:
                    chair_for(F, i, chair_ids)
                    placed += 1
            v0 += W0 + 1
        u += block_u + aisle
    return placed


def office_open(F, d):
    a, rng = _area(F), F.rng
    n = desk_blocks(F, d, ["desk_ws_single", "desk_ws_dual", "desk_ws_laptop", "desk_single_140"],
                    ["office_chair", "office_chair_basic"], max_units=int(4 + 28 * d))
    for _ in range(2):
        if _maybe(F, d, 0.8):
            F.add_wall(rng.choice(["filing_cabinet_2", "filing_cabinet_4", "lateral_file", "bookshelf_office"]))
    p = F.add_wall("copier_floor") if a >= 30 else None
    if a >= 20 and _maybe(F, d, 0.9):
        F.add_wall("water_cooler", corner=True) or F.add_wall("water_cooler")
    for aid in ("plant_medium", "plant_large", "bin_office", "bin_office", "fire_extinguisher"):
        if _maybe(F, d, 0.7):
            F.add_wall(aid, corner=(aid.startswith("plant")))
    if a >= 40 and _maybe(F, d, 0.5):
        F.add_wallmount("whiteboard_wall")
    _decor(F, d, pics=(1, 3), light="ceiling_light_panel", pitch=24)


def office_private(F, d):
    a, rng = _area(F), F.rng
    did = rng.choice(["desk_executive", "desk_ws_dual"]) if a >= 14 else "desk_ws_single"
    desk = F.add_free(did, yaws=(0, 180) if F.rx >= F.rz else (90, 270), margin=6) or F.add_wall(did)
    if desk is not None:
        chair_for(F, desk, ["office_chair_exec", "office_chair"])
        t = F.items[desk]
        fx, fz = _front(t["yaw"])
        # visitor chairs on the far side of the desk (behind its back, facing it)
        for off in (-3, 3):
            v = F.cat.pick("visitor_chair", rng)
            vyaw = t["yaw"]
            ex, ez = F.extent(v, vyaw)
            cx, cz = t["x"] + t["ex"] / 2.0, t["z"] + t["ez"] / 2.0
            cx -= fx * (t["ex"] / 2.0 + ex / 2.0 + 1)
            cz -= fz * (t["ez"] / 2.0 + ez / 2.0 + 1)
            if t["yaw"] in (0, 180):
                cz += off
            else:
                cx += off
            F.add_at("visitor_chair", int(round(cx - ex / 2.0)), int(round(cz - ez / 2.0)), vyaw, k=v["variant"], tucked_into=desk)
    for aid in ("bookshelf_office", "filing_cabinet_4", "plant_medium", "bin_office"):
        if _maybe(F, d, 0.85):
            F.add_wall(aid, corner=aid.startswith("plant"))
    if a >= 16 and _maybe(F, d, 0.6):
        F.add_wall("lobby_couch_2")
    if _maybe(F, d, 0.5):
        F.add_wall("coat_rack", corner=True)
    _decor(F, d, pics=(1, 2), light="ceiling_light_panel", pitch=24)


def meeting_room(F, d):
    a, rng = _area(F), F.rng
    tid = "meeting_table_8" if a >= 24 else ("meeting_table_4" if a >= 12 else "meeting_table_round")
    v = F.cat.pick(tid, rng)
    yaw = 0 if F.rz >= F.rx else 90
    ex, ez = F.extent(v, yaw)
    x, z = (F.rx - ex) // 2, (F.rz - ez) // 2
    t = F.add_at(tid, x, z, yaw, k=v["variant"])
    if t is None:
        t = F.add_free(tid, margin=8)
    if t is not None:
        F.around(t, ["meeting_chair"], per_side=None if tid == "meeting_table_8" else 2)
    if _maybe(F, d, 0.9):
        F.add_wallmount("whiteboard_wall")
    if a >= 14 and _maybe(F, d, 0.8):
        F.add_wallmount("wall_screen_70")
    for aid in ("plant_medium", "bin_office", "water_cooler"):
        if _maybe(F, d, 0.5):
            F.add_wall(aid, corner=aid.startswith("plant"))
    _decor(F, d, pics=(0, 1), light="ceiling_light_panel", pitch=24)


def lobby(F, d):
    a, rng = _area(F), F.rng
    rd = F.add_wall("reception_desk", prefer_door=False) if a >= 14 else None
    c = F.add_wall(rng.choice(["lobby_couch_3", "lobby_couch_2"]), opposite=rd)
    if c is not None:
        s = F.items[c]
        fx, fz = _front(s["yaw"])
        F.add_free("lobby_table", near_xz=(s["x"] + s["ex"] / 2 + fx * 9, s["z"] + s["ez"] / 2 + fz * 9), margin=3)
    for _ in range(2):
        if _maybe(F, d, 0.8):
            F.add_free("lobby_armchair", near_xz=(F.rx / 2, F.rz / 2), margin=4)
    for aid in ("plant_large", "plant_large", "waiting_bench_3", "vending_machine", "water_cooler", "elevator_bench",
                "fire_extinguisher", "bin_office"):
        if _maybe(F, d, 0.7):
            F.add_wall(aid, corner=aid.startswith("plant"))
    _decor(F, d, pics=(1, 3), light="ceiling_light_panel", pitch=28)


def server_room(F, d):
    n = max(2, int(F.rz / 10)) if F.rx >= 10 else 2
    fill_wall(F, ["server_rack", "server_rack_open"], "N", max_n=n)
    if F.rx * F.rz * M2 >= 12:
        fill_wall(F, ["server_rack"], "S", max_n=n)
    F.add_wallmount("ac_split_unit")
    F.add_wall("fire_extinguisher")
    F.lights("ceiling_light_tube", pitch=24)


def break_room(F, d):
    kitchen_run_sparse = F.add_wall("counter_base_90")
    if kitchen_run_sparse is not None:
        _wall_over(F, kitchen_run_sparse, "cabinet_wall_60")
        F.add_on("coffee_machine", kitchen_run_sparse)
        F.add_on("microwave", kitchen_run_sparse)
    F.add_wall("fridge_small") or F.add_wall("fridge_tall")
    t = F.add_free("kitchen_table", margin=6)
    if t is not None:
        F.around(t, ["dining_chair", "office_chair_basic"], per_side=2)
    for aid in ("vending_machine", "water_cooler", "bin_recycling", "plant_medium"):
        if _maybe(F, d, 0.6):
            F.add_wall(aid, corner=aid.startswith("plant"))
    _decor(F, d, pics=(0, 1), light="ceiling_light_panel", pitch=24)


def storage(F, d):
    rng = F.rng
    for w in "NSWE":
        fill_wall(F, ["shelf_steel_unit", "parts_bin_shelf"], w, max_n=int(1 + 3 * d))
    for _ in range(int(2 + 6 * d)):
        F.add_free(rng.choice(["box_small", "box_medium", "box_large", "crate_wood_s", "crate_wood_m"]), margin=2, tries=40)
    if _maybe(F, d, 0.5):
        F.add_free("pallet_load_2", margin=6, tries=40)
    F.lights("ceiling_light_tube", pitch=24)


# -------------------------------------------------------------------- shops ---
def shop_floor(F, d):
    a, rng = _area(F), F.rng
    style = rng.choice(["grocery", "grocery", "clothes"])
    cash = F.add_wall("counter_cashier", prefer_door=True)
    if cash is not None and _maybe(F, d, 0.7):
        F.add_on("shopping_basket", cash)
    for w in "WNE":
        if style == "grocery":
            fill_wall(F, ["shelf_wall_full", "shelf_wall_half", "shelf_wall_full"], w, max_n=int(2 + 8 * d), start=3)
        else:
            fill_wall(F, ["shelf_wall_half", "shoe_shelf", "clothing_rack_straight"], w, max_n=int(2 + 6 * d), start=3)
    if a >= 25:
        fill_wall(F, ["fridge_display"], "S", max_n=int(1 + 3 * d), start=3)
    orient, U, V = _orient(F)
    D0, W0 = _unit_ext(F, orient, "shelf_gondola_full")
    u = 13
    while u + D0 <= U - 13:
        v0 = 13
        while v0 + W0 <= V - 13:
            if style == "grocery":
                _place_unit(F, orient, rng.choice(["shelf_gondola_full", "shelf_gondola_half", "shelf_gondola_full"]), u, v0, True)
            else:
                aid = rng.choice(["clothing_rack_straight", "clothes_table", "clothing_rack_round", "display_table_goods"])
                _place_unit(F, orient, aid, u, v0 + rng.randint(0, 3), True)
            v0 += W0 + 1
        u += D0 + 10
    if style == "clothes":
        for _ in range(int(1 + 3 * d)):
            F.add_free("mannequin", margin=6, tries=40)
    if _maybe(F, d, 0.6):
        F.add_wall("freezer_chest")
    for _ in range(int(1 + 2 * d)):
        F.add_free(rng.choice(["shopping_cart", "shopping_basket"]), margin=3, tries=30)
    for aid in ("plant_medium", "water_cooler", "bin_office", "fire_extinguisher"):
        if _maybe(F, d, 0.5):
            F.add_wall(aid, corner=aid.startswith("plant"))
    _decor(F, d, pics=(0, 2), light="ceiling_light_panel", pitch=24)


# ---------------------------------------------------------- industrial & ops ---
def warehouse_floor(F, d):
    rng = F.rng
    orient, U, V = _orient(F)
    D0, W0 = _unit_ext(F, orient, "rack_bay_3")
    u = 16
    cap = int(6 + 60 * d)
    n = 0
    while u + 2 * D0 <= U - 16 and n < cap:
        v0 = 16
        while v0 + W0 <= V - 16 and n < cap:
            aid = rng.choice(["rack_bay_3", "rack_bay_3", "rack_bay_2", "rack_bay_4"])
            k = rng.randrange(3)
            for front_plus_u, du in ((False, u), (True, u + D0)):
                if _place_unit(F, orient, aid, du, v0, front_plus_u, k=k) is not None:
                    n += 1
            v0 += W0
        u += 2 * D0 + 24
    for _ in range(int(2 + 8 * d)):
        F.add_free(rng.choice(["pallet_load_2", "pallet_load_4", "pallet", "barrel_steel", "crate_wood_l", "fuel_drum_pallet_4"]),
                   margin=14, tries=60)
    if _maybe(F, d, 0.9):
        F.add_free("forklift", margin=12, tries=80)
    if _maybe(F, d, 0.7):
        F.add_free("pallet_jack", margin=8, tries=60)
    for aid in ("workbench", "tool_chest", "locker_bank_3", "fire_extinguisher", "bin_wheelie", "gas_cylinder"):
        if _maybe(F, d, 0.6):
            F.add_wall(aid)
    F.lights("ceiling_light_highbay", pitch=48)


def hangar_floor(F, d):
    rng = F.rng
    for w in "NSWE":
        if rng.random() < 0.8:
            fill_wall(F, ["workbench", "tool_chest", "workbench_drawers", "shelf_steel_unit", "parts_bin_shelf"], w,
                      max_n=int(1 + 4 * d), start=rng.randint(0, 8), gap=rng.randint(0, 3))
    for aid in ("tool_cart_aircraft", "tool_cart_aircraft", "tow_bar", "ladder_step", "fuel_drum", "fuel_drum_pallet_4",
                "generator_set", "air_compressor", "wheel_chock", "gas_cylinder", "locker_bank_3", "fire_extinguisher",
                "bin_wheelie", "pallet_load_2", "crate_wood_l"):
        if _maybe(F, d, 0.6):
            F.add_wall(aid) or F.add_free(aid, margin=14, tries=40)
    F.lights("ceiling_light_highbay", pitch=64)


def workshop(F, d):
    fill_wall(F, ["workbench", "tool_chest", "workbench_drawers"], rng_wall(F), max_n=3)
    for aid in ("shelf_steel_unit", "parts_bin_shelf", "tool_rack_wall", "air_compressor", "gas_cylinder", "fire_extinguisher",
                "bin_wheelie", "locker_single"):
        if _maybe(F, d, 0.7):
            (F.add_wallmount(aid) if aid == "tool_rack_wall" else F.add_wall(aid))
    for _ in range(int(1 + 3 * d)):
        F.add_free(F.rng.choice(["crate_wood_s", "crate_wood_m", "barrel_steel", "pallet"]), margin=4, tries=40)
    F.lights("ceiling_light_highbay", pitch=40)


def rng_wall(F):
    return F.rng.choice("NSWE")


def control_room(F, d):
    a, rng = _area(F), F.rng
    disp = F.add_wallmount("wall_display_big", walls="W" if F.rx <= F.rz else "N") or F.add_wallmount("wall_display_big")
    orient, U, V = _orient(F)
    D0, W0 = _unit_ext(F, orient, "operator_desk_dual")
    cd = 5
    u = 14
    rows = 0
    while u + D0 + cd <= U - 6 and rows < int(1 + 3 * d + 1):
        v0 = 6
        while v0 + W0 <= V - 6:
            i = _place_unit(F, orient, rng.choice(["operator_desk_dual", "operator_desk_triple", "atc_console"]), u, v0, True)
            if i is not None:
                chair_for(F, i, ["ops_chair"])
            v0 += W0 + 2
        u += D0 + cd + 6
        rows += 1
    for aid in ("radar_console", "radio_rack", "radio_rack", "server_rack", "locker_single", "fire_extinguisher"):
        if _maybe(F, d, 0.7):
            F.add_wall(aid)
    if a >= 40 and _maybe(F, d, 0.7):
        F.add_free("map_table", margin=10, tries=60)
    for aid in ("flag_stand", "plant_medium", "bin_office"):
        if _maybe(F, d, 0.5):
            F.add_wall(aid, corner=True)
    _decor(F, d, pics=(0, 1), light="ceiling_light_panel", pitch=24)


def briefing_room(F, d):
    a = _area(F)
    t = F.add_free("briefing_table", yaws=(0, 180) if F.rz >= F.rx else (90, 270), margin=12)
    n = 0
    orient, U, V = _orient(F)
    base = 0 if F.rz >= F.rx else 90
    for r in range(3):
        if t is None:
            break
        n += len(F.around(t, ["briefing_chair"], per_side=3))
        break
    F.add_wallmount("wall_display_big")
    if a >= 20:
        F.add_free("map_table", margin=10, tries=40)
    for aid in ("flag_stand", "locker_single", "plant_medium"):
        if _maybe(F, d, 0.5):
            F.add_wall(aid, corner=True)
    _decor(F, d, pics=(0, 1), light="ceiling_light_panel", pitch=24)


def barracks(F, d):
    rng = F.rng
    walls = "WE" if F.rz >= F.rx else "NS"
    for w in walls:
        placed = fill_wall(F, ["bed_barracks", "bunk_barracks"], w, max_n=int(2 + 8 * d), gap=3)
        for i in placed:
            if rng.random() < 0.7:
                _beyond_foot(F, i, "footlocker")
    fill_wall(F, ["locker_bank_3", "locker_single"], "N" if walls == "WE" else "W", max_n=2)
    F.add_wall("bench_locker")
    F.add_wall("fire_extinguisher")
    F.lights("ceiling_light_panel", pitch=24)


def _beyond_foot(F, bed, aid):
    t = F.items[bed]
    fx, fz = _front(t["yaw"])
    v = F.cat.pick(aid, F.rng)
    ex, ez = F.extent(v, t["yaw"])
    cx, cz = t["x"] + t["ex"] / 2.0, t["z"] + t["ez"] / 2.0
    cx += fx * (t["ex"] / 2.0 + ex / 2.0)
    cz += fz * (t["ez"] / 2.0 + ez / 2.0)
    return F.add_at(aid, int(round(cx - ex / 2.0)), int(round(cz - ez / 2.0)), t["yaw"], k=v["variant"])


def locker_room(F, d):
    for w in "NS" if F.rx >= F.rz else "WE":
        fill_wall(F, ["locker_bank_6", "locker_bank_3", "locker_single"], w, max_n=int(2 + 4 * d))
    for _ in range(2):
        F.add_free("bench_locker", yaws=(0, 180) if F.rx < F.rz else (90, 270), margin=10, tries=60)
    F.add_wall("bin_wheelie")
    F.lights("ceiling_light_panel", pitch=24)


def corridor(F, d):
    rng = F.rng
    for aid in ("fire_extinguisher", "bin_office", "plant_medium"):
        if _maybe(F, d, 0.4):
            F.add_wall(aid, corner=True)
    for _ in range(rng.randint(0, 2)):
        F.add_wallmount(rng.choice(["wall_picture_m", "wall_clock", "wall_picture_l"]))
    F.add_wallmount("exit_sign") if _maybe(F, d, 0.5) else None
    F.lights("ceiling_light_tube", pitch=32)


def _decor(F, d, pics=(0, 2), light="ceiling_light_pendant", pitch=32):
    rng = F.rng
    n = rng.randint(*pics)
    for _ in range(int(round(n * (0.4 + 0.6 * d)))):
        F.add_wallmount(rng.choice(["wall_picture_s", "wall_picture_m", "wall_picture_l"]))
    if _maybe(F, d, 0.4):
        F.add_wallmount("wall_clock")
    if _maybe(F, d, 0.35):
        F.add_wallmount("radiator_panel")
    if light:
        F.lights(light, pitch=pitch)
    if _maybe(F, d, 0.5):
        F.add_ceiling("smoke_detector", F.rx // 2, F.rz // 2)


RECIPES = {
    "living_room": living_room, "bedroom": bedroom, "kitchen": kitchen, "bathroom": bathroom,
    "office_open": office_open, "office_private": office_private, "meeting_room": meeting_room, "lobby": lobby,
    "server_room": server_room, "break_room": break_room, "storage": storage, "shop_floor": shop_floor,
    "warehouse_floor": warehouse_floor, "hangar_floor": hangar_floor, "workshop": workshop,
    "control_room": control_room, "briefing_room": briefing_room, "barracks": barracks, "locker_room": locker_room,
    "corridor": corridor,
}


def furnish_room(cat, room_type, rx, rz, clear, keepouts=(), seed=0, density=1.0):
    rng = random.Random(seed)
    F = Furnisher(cat, rx, rz, clear, keepouts=keepouts, rng=rng, room_type=room_type)
    RECIPES[room_type](F, density)
    if len(keepouts) >= 2:
        F.repair_passages(keepouts)
    F.compact()
    return F
