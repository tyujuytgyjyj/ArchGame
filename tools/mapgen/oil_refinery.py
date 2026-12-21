#!/usr/bin/env python3
"""Oil Refinery (1.0 km) map generator for ArchGame Phase 8.

Features:
- Coastal industrial peninsula (1024 x 1024 m) with sea access & loading jetty.
- 3 tall structural distillation towers, 10-tank farm (floating-roof & fixed-roof
  tanks filled with crude_oil & flammable_fuel), elevated pipe_steel pipe racks
  carrying fuel conduits across the yard, flare stack, 2 pump houses, control
  building, truck loading docks, and coastal jetty.
- Explosions chain across the tank farm, fires spread along pipe racks, and
  burning tanks boil over and collapse via Phase 7 Structural Realism.
- 3 primary objectives + 1 bonus objective (including Alarm Phase heist).
"""

import argparse
import os
import random
import sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)
import common as C  # noqa: E402

P = C.P


def build_terrain(seed):
    hm = C.CustomHeightmap(size_m=1024.0, spacing=2.0, sea_level=0.0, default_surf=C.SURF_DIRT)
    X, Z = hm.grid_xz()
    # Gentle coastal industrial ground to the north/center; ocean to the south (z > 210)
    shore_z = 210.0 + 18.0 * np.sin(X * 0.008)
    land_h = 5.0 + 3.0 * np.sin(X * 0.009) * np.cos(Z * 0.008) + np.clip((-Z - 260.0) * 0.08, 0.0, 26.0)
    sea_t = C._smoothstep(shore_z - 22.0, shore_z + 28.0, Z)
    hm.h = (land_h * (1.0 - sea_t) + (-6.5) * sea_t).astype(np.float32)

    hm.surf[:] = C.SURF_DIRT
    hm.surf[Z > shore_z - 12.0] = C.SURF_SAND
    hm.surf[hm.h < 0.0] = C.SURF_SEABED
    hm.surf[hm.h > 14.0] = C.SURF_GRASS

    # Flat refinery industrial pad (x: -280..280, z: -240..185) at y = 5.0 m
    hm.flatten_rect(-280.0, -240.0, 280.0, 185.0, 5.0, blend=24.0, surf=C.SURF_ASPHALT)
    return hm


# ---- refinery voxel structure builders ----
def _build_tank(bb, sx, sz, by, floating_roof=False, fuel_pal="crude_oil_dark"):
    cx, cz = sx // 2, sz // 2
    r = min(sx, sz) // 2 - 1
    h = 28 if floating_roof else 34
    # Concrete containment pad
    bb.cylinder(cx, cz, r, by, by + 2, P["concrete_dark_0"])
    # Outer steel shell (2 voxels thick)
    bb.cylinder(cx, cz, r, by + 2, by + h, P["steel_white"] if not floating_roof else P["steel_grey_0"],
                hollow_r=max(2, r - 2))
    # Flammable liquid fill inside the tank!
    fill_top = by + h - 5 if floating_roof else by + h - 4
    bb.cylinder(cx, cz, max(2, r - 2), by + 2, fill_top, P[fuel_pal])
    # Top roof (recessed floating roof or domed/flat fixed roof)
    if floating_roof:
        bb.cylinder(cx, cz, max(2, r - 2), fill_top, fill_top + 2, P["steel_grey_1"])
    else:
        bb.cylinder(cx, cz, r, by + h, by + h + 2, P["steel_white"])
        bb.cylinder(cx, cz, max(2, r - 4), by + h + 2, by + h + 4, P["steel_grey_0"])
    # Side fuel manifold nozzle so pipe racks couple into tank fuel
    bb.box(0, by + 12, cz - 2, 4, by + 16, cz + 2, P["fuel_amber"])
    bb.box(sx - 4, by + 12, cz - 2, sx, by + 16, cz + 2, P["fuel_amber"])
    return by + h + 4


def _build_distillation_tower(bb, sx, sz, by):
    cx, cz = sx // 2, sz // 2
    # Structural steel frame + tall vertical fractionating column + catwalks
    h = 112  # 28 m tall
    bb.box(0, by, 0, sx, by + 4, sz, P["rebar_concrete_0"])
    # 4 corner steel frame columns
    for dx in (2, sx - 5):
        for dz in (2, sz - 5):
            bb.box(dx, by + 4, dz, dx + 3, by + h - 12, dz + 3, P["steel_dark_0"])
    # Horizontal catwalk decks every 24 voxels (6 m)
    for y in range(by + 20, by + h - 10, 24):
        bb.box(2, y, 2, sx - 2, y + 2, sz - 2, P["steel_grey_0"])
    # Central steel pressure vessel filled with hot fuel
    r = min(sx, sz) // 3
    bb.cylinder(cx, cz, r, by + 4, by + h, P["pipe_steel_grey"], hollow_r=max(2, r - 2))
    bb.cylinder(cx, cz, max(2, r - 2), by + 6, by + h - 6, P["fuel_amber"])
    bb.cylinder(cx, cz, r, by + h, by + h + 3, P["steel_grey_1"])
    bb.box(cx - 1, by + h + 3, cz - 1, cx + 1, by + h + 9, cz + 1, P["light_red_beacon"])
    return by + h + 9

    C.add_industrial_catwalk_ladder(bb, sx, sz, by, h, steel_pal=P["steel_dark_0"], rail_pal=P["fuel_amber"], ladder_pal=P["steel_white"])

def _build_pipe_rack(bb, sx, sz, by, axis="x"):
    # Elevated structural steel trestle carrying pipe_steel & flammable_fuel conduits!
    y_deck = by + 14  # 3.5 m clearance
    if axis == "x":
        for x in range(2, sx - 2, 24):
            bb.box(x, by, 1, x + 2, y_deck + 2, 3, P["steel_dark_0"])
            bb.box(x, by, sz - 3, x + 2, y_deck + 2, sz - 1, P["steel_dark_0"])
            bb.box(x, y_deck, 1, x + 2, y_deck + 2, sz - 1, P["steel_grey_0"])
        # Continuous pipes along X: steel jacket + flammable fuel core
        bb.box(0, y_deck + 2, 2, sx, y_deck + 5, 5, P["pipe_steel_grey"])
        bb.box(0, y_deck + 3, 3, sx, y_deck + 4, 4, P["fuel_amber"])
        bb.box(0, y_deck + 2, sz - 5, sx, y_deck + 5, sz - 2, P["pipe_steel_yellow"])
        bb.box(0, y_deck + 3, sz - 4, sx, y_deck + 4, sz - 3, P["crude_oil_dark"])
    else:
        for z in range(2, sz - 2, 24):
            bb.box(1, by, z, 3, y_deck + 2, z + 2, P["steel_dark_0"])
            bb.box(sx - 3, by, z, sx - 1, y_deck + 2, z + 2, P["steel_dark_0"])
            bb.box(1, y_deck, z, sx - 1, y_deck + 2, z + 2, P["steel_grey_0"])
        bb.box(2, y_deck + 2, 0, 5, y_deck + 5, sz, P["pipe_steel_grey"])
        bb.box(3, y_deck + 3, 0, 4, y_deck + 4, sz, P["fuel_amber"])
        bb.box(sx - 5, y_deck + 2, 0, sx - 2, y_deck + 5, sz, P["pipe_steel_yellow"])
        bb.box(sx - 4, y_deck + 3, 0, sx - 3, y_deck + 4, sz, P["crude_oil_dark"])
    return y_deck + 6


def _build_flare_stack(bb, sx, sz, by):
    cx, cz = sx // 2, sz // 2
    h = 136  # 34 m tall
    bb.box(0, by, 0, sx, by + 4, sz, P["rebar_concrete_0"])
    # Lattice tower + central gas pipe
    for dx in (2, sx - 4):
        for dz in (2, sz - 4):
            bb.box(dx, by + 4, dz, dx + 2, by + h - 20, dz + 2, P["steel_red"])
    for y in range(by + 16, by + h - 20, 20):
        bb.box(2, y, 2, sx - 2, y + 2, sz - 2, P["steel_white"])
        bb.box(4, y, 4, sx - 4, y + 2, sz - 4, 0)
    bb.cylinder(cx, cz, 2, by + 4, by + h, P["pipe_steel_red"])
    bb.box(cx - 2, by + h, cz - 2, cx + 2, by + h + 6, cz + 2, P["flare_flame"])
    return by + h + 6


def _build_pump_house(bb, sx, sz, by):
    h = 22
    bb.box(0, by, 0, sx, by + 2, sz, P["rebar_concrete_0"])
    bb.hollow_box(0, by + 2, 0, sx, by + h, sz, P["concrete_mid_0"], wall=2)
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["sheet_grey_1"])
    # Interior pump skids + fuel pipes
    bb.box(6, by + 2, 6, sx - 6, by + 8, sz - 6, P["pipe_steel_red"])
    bb.box(8, by + 4, 8, sx - 8, by + 7, sz - 8, P["fuel_amber"])
    return by + h + 2


def _build_control_building(bb, sx, sz, by):
    h = 28
    bb.box(0, by, 0, sx, by + 2, sz, P["rebar_concrete_0"])
    bb.hollow_box(0, by + 2, 0, sx, by + h, sz, P["concrete_light_0"], wall=2)
    bb.box(0, by + 14, 0, sx, by + 16, sz, P["rebar_concrete_0"])
    # Wide control room observation window
    bb.box(6, by + 18, 0, sx - 6, by + 25, 2, P["glass_teal"])
    bb.box(6, by + 18, sz - 2, sx - 6, by + 25, sz, P["glass_teal"])
    bb.box(0, by + h, 0, sx, by + h + 3, sz, P["concrete_dark_0"])
    return by + h + 3


def _build_loading_dock(bb, sx, sz, by):
    h = 20
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    for x in range(2, sx - 2, 18):
        bb.box(x, by + 2, 2, x + 2, by + h, 4, P["steel_yellow"])
        bb.box(x, by + 2, sz - 4, x + 2, by + h, sz - 2, P["steel_yellow"])
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["sheet_blue_0"])
    # Fuel loading manifold overhead
    bb.box(2, by + h - 4, sz // 2 - 2, sx - 2, by + h - 1, sz // 2 + 2, P["pipe_steel_yellow"])
    bb.box(2, by + h - 3, sz // 2 - 1, sx - 2, by + h - 2, sz // 2 + 1, P["fuel_clear"])
    return by + h + 2


def _build_jetty(bb, sx, sz, by):
    # Concrete deck over water supported by pilings + coastal fuel pipeline
    deck_y = by + 28  # ~2.0 m above sea level (found_y is seabed)
    for x in range(2, sx - 2, 16):
        for z in range(2, sz - 2, 20):
            bb.box(x, 0, z, x + 3, deck_y, z + 3, P["rebar_concrete_0"])
    bb.box(0, deck_y, 0, sx, deck_y + 3, sz, P["concrete_dark_0"])
    bb.box(2, deck_y + 3, 0, 5, deck_y + 6, sz, P["pipe_steel_yellow"])
    bb.box(3, deck_y + 4, 0, 4, deck_y + 5, sz, P["crude_oil_dark"])
    return deck_y + 6


def generate(out_dir, seed=2082, log=print):
    rng = random.Random(seed)
    hm = build_terrain(seed)
    lay = C.MapLayout()

    # 1. Refinery roads
    lay.add_road(C.ROAD_ARTERIAL, "x", -260.0, 150.0, 260.0, 150.0, 12.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_LOCAL, "z", -220.0, -210.0, -220.0, 150.0, 10.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_LOCAL, "z", 220.0, -210.0, 220.0, 150.0, 10.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_LOCAL, "x", -220.0, -210.0, 220.0, -210.0, 10.0, hm, surf=C.SURF_ASPHALT)

    # 2. Tank Farm: 10 tanks in 2x5 grid (x: -175..-25, z: -155..35)
    # Placed close enough (~4-5 m gaps + connecting fuel pipe racks) for realistic chain explosions!
    tanks = []
    tank_xs = [-170.0, -142.0, -114.0, -86.0, -58.0]
    tank_zs = [-145.0, -105.0]
    for ri, tz in enumerate(tank_zs):
        for ci, tx in enumerate(tank_xs):
            floating = ((ri + ci) % 2 == 0)
            fpal = "fuel_amber" if floating else "crude_oil_dark"
            t = C.make_building(lay, hm, "fuel_tank", tx, tz, tx + 20.0, tz + 20.0,
                                lambda bb, sx, sz, by, fl=floating, fp=fpal: _build_tank(bb, sx, sz, by, fl, fp),
                                zone=2, front="-z", floors=1, seed=seed + ri * 10 + ci,
                                lod_pal=P["steel_white"] if not floating else P["steel_grey_0"], glass_pct=0)
            tanks.append(t)

    # 3. Elevated Pipe Racks connecting tank rows and leading east to Distillation Towers & south to Jetty
    # Marked as kind="bridge" so elevated pipe racks pass cleanly over yard lanes
    C.make_building(lay, hm, "bridge", -170.0, -121.0, 85.0, -115.0,
                    lambda bb, sx, sz, by: _build_pipe_rack(bb, sx, sz, by, "x"),
                    zone=2, front="-z", floors=1, seed=seed + 100, lod_pal=P["pipe_steel_yellow"], glass_pct=0)
    C.make_building(lay, hm, "bridge", -170.0, -81.0, 85.0, -75.0,
                    lambda bb, sx, sz, by: _build_pipe_rack(bb, sx, sz, by, "x"),
                    zone=2, front="-z", floors=1, seed=seed + 101, lod_pal=P["pipe_steel_grey"], glass_pct=0)
    C.make_building(lay, hm, "bridge", -32.0, -120.0, -26.0, 175.0,
                    lambda bb, sx, sz, by: _build_pipe_rack(bb, sx, sz, by, "z"),
                    zone=2, front="-x", floors=1, seed=seed + 102, lod_pal=P["pipe_steel_yellow"], glass_pct=0)

    # 4. 3 Tall Distillation Towers (east sector, x: 92..180, z: -145..-60)
    towers = []
    for i, (tx, tz) in enumerate([(95.0, -135.0), (130.0, -135.0), (165.0, -135.0)]):
        tw = C.make_building(lay, hm, "fuel_tank", tx, tz, tx + 18.0, tz + 18.0, _build_distillation_tower,
                             zone=2, front="-z", floors=4, seed=seed + 200 + i, lod_pal=P["pipe_steel_grey"], glass_pct=0)
        towers.append(tw)

    # 5. Flare Stack (north-east corner)
    C.make_building(lay, hm, "atc_tower", 160.0, -185.0, 172.0, -173.0, _build_flare_stack,
                    zone=2, front="-z", floors=3, seed=seed + 210, lod_pal=P["steel_red"], glass_pct=0)

    # 6. 2 Pump Houses
    C.make_building(lay, hm, "warehouse", -140.0, -35.0, -110.0, -15.0, _build_pump_house,
                    zone=2, front="+z", floors=1, seed=seed + 220, lod_pal=P["concrete_mid_0"], glass_pct=0)
    C.make_building(lay, hm, "warehouse", 95.0, -35.0, 125.0, -15.0, _build_pump_house,
                    zone=2, front="+z", floors=1, seed=seed + 221, lod_pal=P["concrete_mid_0"], glass_pct=0)

    # 7. Control Building (HQ & heist target)
    ctrl = C.make_building(lay, hm, "hq", 85.0, 45.0, 125.0, 75.0, _build_control_building,
                           zone=2, front="+z", floors=2, seed=seed + 230, lod_pal=P["concrete_light_0"], glass_pct=25)

    # 8. Truck Loading Docks (south-west yard)
    C.make_building(lay, hm, "warehouse", -165.0, 55.0, -105.0, 82.0, _build_loading_dock,
                    zone=2, front="+z", floors=1, seed=seed + 240, lod_pal=P["sheet_blue_0"], glass_pct=0)

    # 9. Coastal Loading Jetty extending into the sea (z: 185..315)
    C.make_building(lay, hm, "pier", -38.0, 185.0, -14.0, 315.0, _build_jetty,
                    zone=2, front="+z", floors=1, seed=seed + 250, found_depth=1.0, lod_pal=P["concrete_dark_0"], glass_pct=0)

    # 10. Props
    templates, names = C.PR.build_templates(seed)
    tmap = {n: i for i, n in enumerate(names)}
    lamp_id = tmap.get("street_lamp", 0)
    crate_id = tmap.get("crate", 0)
    for lx in range(-180, 200, 60):
        px, pz = float(lx), 138.0
        lay.prop_inst.append((lamp_id, 1, px, hm.sample(px, pz), pz, 0.0, rng.randrange(1 << 30)))
    for (cx, cz) in [(-185.0, 110.0), (-178.0, 110.0), (65.0, 110.0), (140.0, 110.0)]:
        lay.prop_inst.append((crate_id, 2, cx, hm.sample(cx, cz), cz, rng.uniform(0, 6.28), rng.randrange(1 << 30)))

    # 11. POIs & Mission sites
    lay.add_poi("spawn_player", 10.0, 5.0, 130.0, 3.14159)
    lay.add_poi("hq_terminal", 24.0, 5.0, 130.0, 3.14159)
    lay.add_poi("humvee_spawn", -10.0, 5.0, 132.0, 3.14159)
    lay.add_poi("vehicle_spawn", 38.0, 5.0, 132.0, 3.14159)
    lay.add_poi("tank_farm", -104.0, 5.0, -115.0, 0.0)
    lay.add_poi("distillation_towers", 139.0, 5.0, -126.0, 0.0)
    lay.add_poi("control_building", 105.0, 5.0, 60.0, 0.0)
    lay.add_poi("coastal_jetty", -26.0, 5.0, 260.0, 0.0)

    lay.add_mission_site(2, tanks[2].id, -104.0, 5.0, -115.0)
    lay.add_mission_site(2, towers[1].id, 139.0, 5.0, -126.0)
    lay.add_mission_site(2, ctrl.id, 105.0, 5.0, 60.0)

    map_meta = {
        "schema_version": 1,
        "id": "oil_refinery",
        "display_name": "Coastal Oil Refinery",
        "description": "1 km industrial refinery with a 10-tank flammable fuel farm, pipe racks, 3 distillation towers, flare stack, and sea jetty.",
        "size_meters": 1024,
        "difficulty": "Hard",
        "generator": "mapgen_refinery 1.0",
        "seed": seed,
        "spawn_pos": [10.0, 5.0, 130.0],
        "spawn_heading": 180.0,
        "time_of_day": 17.8,
        "weather": "hazy",
        "sea_level": 0.0,
        "has_water": True,
        "desert_sand": False,
        "ambient_audio": "industrial",
        "preview_image": "preview.ppm",
        "allowed_tools": ["explosives", "rocket", "rifle", "wrecking_ball", "car_launcher", "hammer"],
        "allowed_vehicles": ["humvee", "bm21", "yukon", "savana"],
        "allowed_aircraft": [],
        "tips": [
            "Igniting one fuel tank can trigger a chain boil-over across the entire tank farm via pipe racks!",
            "Use Phase 7 Structural Realism to topple the 3 tall distillation towers.",
            "Stealing the Refinery Ledger from the Control Building triggers the security alarm — escape to the jetty!"
        ],
        "pois": [
            {"name": n, "pos": [x, y, z], "yaw": yaw} for (n, x, y, z, yaw) in lay.pois
        ],
        "medals": {
            "gold_seconds": 165.0,
            "silver_seconds": 300.0,
            "bronze_seconds": 520.0
        },
        "objectives": [
            {
                "id": "refinery_tank_farm",
                "title": "Ignite & Destroy Tank Farm",
                "description": "Trigger chain explosions across the 10-tank farm (demolish at least 85 tonnes in the tank yard).",
                "type": "destroy_tonnage",
                "optional": False,
                "target_pos": [-104.0, 8.0, -115.0],
                "target_radius": 95.0,
                "target_tons": 85.0,
                "reward_money": 3200,
                "reward_xp": 300
            },
            {
                "id": "refinery_distillation",
                "title": "Topple Distillation Towers",
                "description": "Collapse the main distillation tower complex in the east sector.",
                "type": "destroy_target",
                "optional": False,
                "target_pos": [139.0, 14.0, -126.0],
                "target_radius": 52.0,
                "target_building_id": towers[1].id,
                "target_tons": 50.0,
                "reward_money": 3500,
                "reward_xp": 320
            },
            {
                "id": "refinery_steal_ledger",
                "title": "Steal Control Ledger & Reach Jetty",
                "description": "Take the refinery manifest from the Control Building and escape to the coastal jetty before the alarm ends.",
                "type": "steal_extract",
                "optional": False,
                "target_pos": [105.0, 5.0, 82.0],
                "target_radius": 10.0,
                "exit_pos": [-26.0, 5.0, 210.0],
                "exit_radius": 20.0,
                "alarm_seconds": 65.0,
                "alarm_guards": 6,
                "reward_money": 4000,
                "reward_xp": 360
            },
            {
                "id": "refinery_bonus_survive",
                "title": "Bonus: Hold the Loading Docks",
                "description": "Reach the truck loading docks to inspect the shipment manifests.",
                "type": "reach_point",
                "optional": True,
                "target_pos": [-135.0, 5.0, 92.0],
                "target_radius": 18.0,
                "reward_money": 1500,
                "reward_xp": 150
            }
        ]
    }

    errors, _ = C.validate_map(lay, hm, map_meta["objectives"], log=log)
    if errors:
        raise RuntimeError(f"Oil Refinery validation failed with {len(errors)} error(s)")
    C.write_map_world(out_dir, map_meta, hm, lay, templates, "mapgen_refinery 1.0", seed, log=log)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=2082)
    args = ap.parse_args()
    generate(os.path.abspath(args.out), seed=args.seed)


if __name__ == "__main__":
    main()
