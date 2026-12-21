#!/usr/bin/env python3
"""Desert Military Base (1.2 km) map generator for ArchGame Phase 8.

Features:
- Desert terrain (1200 x 1200 m) with rolling dunes and dry wadis (no water).
- 800 m asphalt runway + taxiways, 4 hangars, ATC control tower, barracks,
  fuel depot, 3 reinforced ammo bunkers, radar dome, motor pool, perimeter
  fence with 6 watchtowers, and a small supply village outside the base.
- Sand deformation active on desert ground; aircraft & ground vehicles enabled.
- 3 primary objectives + 1 bonus objective (including Alarm Phase heist).
"""

import argparse
import math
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
    hm = C.CustomHeightmap(size_m=1200.0, spacing=2.0, sea_level=-50.0, default_surf=C.SURF_SAND)
    X, Z = hm.grid_xz()
    # Rolling desert dunes + diagonal dry wadi on east side
    dunes = (
        6.5 * np.sin(X * 0.0085 + 0.4) * np.cos(Z * 0.0075 - 0.3)
        + 3.2 * np.sin((X + Z * 0.6) * 0.019 + 1.1)
        + 1.4 * np.cos((X * 0.5 - Z) * 0.038)
    )
    # Perimeter ridge rises gently toward map edges
    edge = np.clip((np.maximum(np.abs(X), np.abs(Z)) - 430.0) / 170.0, 0.0, 1.0)
    ridge = 24.0 * (edge ** 1.8)
    # Dry wadi channel along x ~ 320 + 45*sin(z*0.008)
    wadi_x = 310.0 + 45.0 * np.sin(Z * 0.008)
    wadi = -4.2 * np.exp(-((X - wadi_x) / 36.0) ** 2)
    hm.h = (12.0 + dunes + ridge + wadi).astype(np.float32)

    # Surface painting: desert sand everywhere, rocky ridges on high slopes, dirt in wadi
    hm.surf[:] = C.SURF_SAND
    hm.surf[np.abs(X - wadi_x) < 28.0] = C.SURF_DIRT
    hm.surf[hm.h > 24.0] = C.SURF_ROCK

    # Flatten main military base plateau (x: -260..220, z: -430..430) to y = 12.0 m
    hm.flatten_rect(-270.0, -440.0, 220.0, 440.0, 12.0, blend=28.0, surf=C.SURF_SAND)
    # Flatten supply village plateau outside east gate (x: 340..470, z: -120..120) to y = 12.0 m
    hm.flatten_rect(340.0, -120.0, 470.0, 120.0, 12.0, blend=22.0, surf=C.SURF_DIRT)
    # Flatten access corridor across wadi so road grade stays <= 8%
    hm.flatten_rect(200.0, -24.0, 360.0, 24.0, 12.0, blend=16.0, surf=C.SURF_DIRT)
    return hm


# ---- custom desert military structure builders ----
def _build_hangar(bb, sx, sz, by):
    w = 2
    h = 44  # 11 m tall
    # Concrete slab floor
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    # Side & back walls (open front on -x facing taxiway)
    bb.box(0, by + 2, 0, sx, by + h, w, P["sheet_grey_0"])
    bb.box(0, by + 2, sz - w, sx, by + h, sz, P["sheet_grey_0"])
    bb.box(sx - w, by + 2, 0, sx, by + h, sz, P["sheet_grey_1"])
    # Steel ribs every 20 voxels (5 m)
    for z in range(0, sz, 20):
        bb.box(0, by + 2, z, 3, by + h, min(sz, z + 2), P["steel_dark_0"])
        bb.box(sx - 3, by + 2, z, sx, by + h, min(sz, z + 2), P["steel_dark_0"])
        bb.box(0, by + h - 3, z, sx, by + h, min(sz, z + 2), P["steel_grey_0"])
    # Curved/stepped roof
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["sheet_grey_2"])
    bb.box(4, by + h + 2, 4, sx - 4, by + h + 5, sz - 4, P["sheet_grey_1"])
    return by + h + 5


def _build_atc(bb, sx, sz, by):
    # Concrete shaft + glass observation cab + radar mast
    cx, cz = sx // 2, sz // 2
    # Roomy concrete shaft (interior 22x22 vox) so stairs & landings never clip into walls
    bb.hollow_box(cx - 14, by, cz - 14, cx + 14, by + 64, cz + 14, P["concrete_mid_0"], wall=3)
    # Real open framed entrance doorway into ATC tower (1.25m x 2.25m)
    C.add_breakable_voxel_door(bb, cx - 14, by + 2, cz - 5, axis="x", wall_t=3, width=10, height=18,
                               frame_pal=P["steel_dark_0"], leaf_pal=P["steel_grey_0"],
                               glass_pal=P["glass_blue"], metal_pal=P["steel_dark_1"], brass_pal=P["fuel_amber"])
    # Real walkable floors every 16 vox WITH full stairwell openings + clear climbable flights to observation deck
    for idx, fy in enumerate(range(by + 16, by + 65, 16)):
        if fy < by + 64:
            bb.box(cx - 11, fy, cz - 11, cx + 11, fy + 2, cz + 11, P["rebar_concrete_0"])
        else:
            # Observation deck slab
            bb.box(cx - 18, by + 64, cz - 18, cx + 18, by + 68, cz + 18, P["rebar_concrete_0"])
        y_prev = fy - 16
        if idx % 2 == 0:
            # Full clear opening on +z side; stair climbs +x from cx-8 to cx+7 with wide landings at both ends
            bb.box(cx - 10, fy - 1, cz + 1, cx + 10, fy + 5, cz + 10, 0)
            for s in range(16):
                bb.box(cx - 8 + s, y_prev + 2 + s, cz + 2, cx - 7 + s, y_prev + 3 + s, cz + 9, P["concrete_mid_0"])
        else:
            # Full clear opening on -z side; stair climbs -x from cx+8 to cx-7 with wide landings at both ends
            bb.box(cx - 10, fy - 1, cz - 10, cx + 10, fy + 5, cz - 1, 0)
            for s in range(16):
                bb.box(cx + 8 - s, y_prev + 2 + s, cz - 9, cx + 9 - s, y_prev + 3 + s, cz - 2, P["concrete_mid_0"])
    bb.hollow_box(cx - 17, by + 68, cz - 17, cx + 17, by + 82, cz + 17, P["glass_blue"], wall=2)
    # Corner mullions
    for dx in (-17, 15):
        for dz in (-17, 15):
            bb.box(cx + dx, by + 68, cz + dz, cx + dx + 2, by + 82, cz + dz + 2, P["steel_dark_0"])
    bb.box(cx - 19, by + 82, cz - 19, cx + 19, by + 86, cz + 19, P["concrete_dark_0"])
    bb.box(cx - 2, by + 86, cz - 2, cx + 2, by + 104, cz + 2, P["steel_grey_0"])
    bb.box(cx - 1, by + 104, cz - 1, cx + 1, by + 106, cz + 1, P["light_red_beacon"])
    return by + 106


def _build_bunker(bb, sx, sz, by):
    # Thick reinforced concrete ammunition bunker with blast door
    h = 22
    bb.box(0, by, 0, sx, by + 3, sz, P["rebar_concrete_0"])
    bb.hollow_box(0, by + 3, 0, sx, by + h, sz, P["bunker_concrete_0"], wall=5)
    # Blast door opening on -z face
    cx = sx // 2
    bb.box(cx - 6, by + 3, 0, cx + 6, by + 14, 5, 0)
    bb.box(cx - 6, by + 3, 1, cx + 6, by + 14, 3, P["steel_dark_1"])
    # Reinforced roof + sandbag berm top
    bb.box(0, by + h, 0, sx, by + h + 5, sz, P["rebar_concrete_0"])
    bb.box(4, by + h + 5, 4, sx - 4, by + h + 9, sz - 4, P["desert_brick_1"])
    # Inside ammo crates (flammable wood + fuel)
    bb.box(10, by + 3, 10, sx - 10, by + 10, sz - 10, P["wood_dark_0"])
    bb.box(14, by + 4, 14, sx - 14, by + 9, sz - 14, P["fuel_amber"])
    return by + h + 9


def _build_radar_dome(bb, sx, sz, by):
    cx, cz = sx // 2, sz // 2
    r = min(sx, sz) // 2 - 2
    # Concrete base pedestal
    bb.hollow_box(cx - r, by, cz - r, cx + r, by + 28, cz + r, P["concrete_light_0"], wall=3)
    C.add_breakable_voxel_door(bb, cx - r, by + 2, cz - 5, axis="x", wall_t=3, width=10, height=18,
                               frame_pal=P["steel_dark_0"], leaf_pal=P["steel_grey_0"],
                               glass_pal=P["glass_blue"], metal_pal=P["steel_dark_1"], brass_pal=P["fuel_amber"])
    bb.box(cx - r, by + 28, cz - r, cx + r, by + 32, cz + r, P["rebar_concrete_0"])
    # White radome sphere
    bb.dome(cx, cz, r - 1, by + 32, P["steel_white"], hollow_r=max(2, r - 4))
    bb.box(cx - 1, by + 32 + r, cz - 1, cx + 1, by + 36 + r, cz + 1, P["light_red_beacon"])
    return by + 36 + r


def _build_barracks(bb, sx, sz, by, floors=2):
    fh = 24  # 3.0 m floor-to-floor (2.75 m clear walkable ceiling!)
    for fl in range(floors):
        y0 = by + fl * fh
        bb.box(0, y0, 0, sx, y0 + 2, sz, P["rebar_concrete_0"])
        bb.hollow_box(0, y0 + 2, 0, sx, y0 + fh, sz, P["stucco_ext_sand_0"], wall=2)
        for x in range(8, sx - 8, 14):
            bb.box(x, y0 + 8, 0, x + 6, y0 + 16, 2, P["glass_dark"])
            bb.box(x, y0 + 8, sz - 2, x + 6, y0 + 16, sz, P["glass_dark"])
        if fl == 0:
            dz = max(3, sz // 2 - 5)
            C.add_breakable_voxel_door(bb, 0, y0 + 2, dz, axis="x", wall_t=2, width=10, height=18,
                                       frame_pal=P["steel_dark_0"], leaf_pal=P["wood_dark_0"],
                                       glass_pal=P["glass_blue"], metal_pal=P["steel_grey_0"], brass_pal=P["fuel_amber"])
        if fl + 1 < floors and sx >= 36 and sz >= 16:
            st_w = min(10, sz - 6)
            C.add_walkable_stair_flight(bb, 6, y0 + 2, 3, steps=fh, width=st_w, dir_axis="+x",
                                        step_pal=P["concrete_mid_0"], rail_pal=P["fuel_amber"], post_pal=P["steel_dark_0"])
    top = by + floors * fh
    bb.box(0, top, 0, sx, top + 3, sz, P["concrete_mid_0"])
    for fl in range(1, floors):
        y0 = by + fl * fh
        if sx >= 36 and sz >= 16:
            st_w = min(10, sz - 6)
            bb.box(6, y0, 3, 6 + fh, y0 + 2, 3 + st_w, 0)
    return top + 3


def _build_fuel_tank_depot(bb, sx, sz, by):
    cx, cz = sx // 2, sz // 2
    r = min(sx, sz) // 2 - 2
    h = 26
    bb.cylinder(cx, cz, r, by, by + 2, P["concrete_dark_0"])
    bb.cylinder(cx, cz, r - 1, by + 2, by + h, P["steel_white"], hollow_r=max(2, r - 3))
    bb.cylinder(cx, cz, max(2, r - 3), by + 2, by + h - 3, P["fuel_amber"])
    bb.cylinder(cx, cz, r - 1, by + h, by + h + 2, P["steel_grey_0"])
    return by + h + 2


def _build_watchtower(bb, sx, sz, by):
    h = 34
    # 4 corner steel legs
    for dx in (1, sx - 3):
        for dz in (1, sz - 3):
            bb.box(dx, by, dz, dx + 2, by + h, dz + 2, P["steel_dark_0"])
    # Cross braces
    for y in (by + 10, by + 22):
        bb.box(1, y, 1, sx - 1, y + 2, sz - 1, P["steel_grey_0"])
        bb.box(3, y, 3, sx - 3, y + 2, sz - 3, 0)
        bb.box(1, y + 2, 1, sx - 1, y + 5, 2, P["fuel_amber"])
        bb.box(1, y + 2, sz - 2, sx - 1, y + 5, sz - 1, P["fuel_amber"])
    for y in range(by + 2, by + h + 2):
        bb.box(2, y, sz // 2 - 2, 3, y + 1, sz // 2 - 1, P["fuel_amber"])
        bb.box(2, y, sz // 2 + 1, 3, y + 1, sz // 2 + 2, P["fuel_amber"])
        if y % 3 == 0:
            bb.box(2, y, sz // 2 - 2, 3, y + 1, sz // 2 + 2, P["steel_white"])
    # Guard booth
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["concrete_mid_0"])
    bb.hollow_box(0, by + h + 2, 0, sx, by + h + 12, sz, P["sheet_grey_1"], wall=1)
    bb.hollow_box(0, by + h + 6, 0, sx, by + h + 10, sz, P["glass_clear"], wall=1)
    bb.box(0, by + h + 12, 0, sx, by + h + 14, sz, P["steel_dark_0"])
    return by + h + 14


def _build_village_house(bb, sx, sz, by):
    h = 16
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    bb.hollow_box(0, by + 2, 0, sx, by + h, sz, P["desert_brick_0"], wall=2)
    bb.box(sx // 2 - 3, by + 2, 0, sx // 2 + 3, by + 11, 2, 0)
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["desert_brick_2"])
    # Low parapet
    bb.hollow_box(0, by + h + 2, 0, sx, by + h + 5, sz, P["desert_brick_1"], wall=1)
    return by + h + 5


def _build_motor_pool_shed(bb, sx, sz, by):
    h = 20
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    for x in range(1, sx - 2, 16):
        bb.box(x, by + 2, 1, x + 2, by + h, 3, P["steel_dark_0"])
        bb.box(x, by + 2, sz - 3, x + 2, by + h, sz - 1, P["steel_dark_0"])
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["sheet_green_0"])
    return by + h + 2


def generate(out_dir, seed=2081, log=print):
    rng = random.Random(seed)
    hm = build_terrain(seed)
    lay = C.MapLayout()

    # 1. Runway (800 m long along Z at x = -180, width 34 m) & taxiways
    lay.add_road(C.ROAD_RUNWAY, "z", -180.0, -400.0, -180.0, 400.0, 34.0, hm, surf=C.SURF_RUNWAY)
    lay.add_road(C.ROAD_TAXIWAY, "z", -115.0, -340.0, -115.0, 340.0, 16.0, hm, surf=C.SURF_ASPHALT)
    for tz in (-320.0, 0.0, 320.0):
        lay.add_road(C.ROAD_TAXIWAY, "x", -180.0, tz, -115.0, tz, 14.0, hm, surf=C.SURF_ASPHALT)
    # Main base spine road + east access road to supply village
    lay.add_road(C.ROAD_ARTERIAL, "z", 40.0, -340.0, 40.0, 340.0, 12.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_LOCAL, "x", -115.0, 0.0, 40.0, 0.0, 10.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_LOCAL, "x", 40.0, 0.0, 440.0, 0.0, 10.0, hm, surf=C.SURF_DIRT)
    lay.pads.append(("apron", -105.0, -240.0, -30.0, 240.0, 12.0))
    lay.pads.append(("helipad", -10.0, 140.0, 16.0, 166.0, 12.0))

    # 2. 4 Hangars along apron east edge (x: -88..-44)
    for idx, hz in enumerate((-210.0, -120.0, 60.0, 150.0)):
        C.make_building(lay, hm, "hangar", -88.0, hz, -44.0, hz + 38.0, _build_hangar,
                        zone=2, front="-x", floors=1, seed=seed + idx, lod_pal=P["sheet_grey_0"])

    # 3. ATC Control Tower
    atc = C.make_building(lay, hm, "atc_tower", -24.0, -68.0, -8.0, -52.0, _build_atc,
                          zone=2, front="-x", floors=4, seed=seed + 10, lod_pal=P["concrete_mid_0"], glass_pct=25)

    # 4. Barracks (3 buildings, east of spine road)
    for i, bz in enumerate((-190.0, -145.0, -100.0)):
        C.make_building(lay, hm, "office", 65.0, bz, 105.0, bz + 18.0,
                        lambda bb, sx, sz, by: _build_barracks(bb, sx, sz, by, 2),
                        zone=1, front="-x", floors=2, seed=seed + 20 + i, lod_pal=P["stucco_ext_sand_0"])

    # 5. Motor Pool (HQ & vehicle shed near spawn)
    C.make_building(lay, hm, "warehouse", 65.0, 40.0, 105.0, 64.0, _build_motor_pool_shed,
                    zone=2, front="-x", floors=1, seed=seed + 30, lod_pal=P["sheet_green_0"])
    hq = C.make_building(lay, hm, "hq", 65.0, 82.0, 95.0, 104.0,
                         lambda bb, sx, sz, by: _build_barracks(bb, sx, sz, by, 2),
                         zone=2, front="-x", floors=2, seed=seed + 31, lod_pal=P["concrete_light_0"])

    # 6. Fuel Depot (4 tanks in north-east compound)
    fuel_tanks = []
    for i, (fx, fz) in enumerate([(135.0, -220.0), (165.0, -220.0), (135.0, -188.0), (165.0, -188.0)]):
        t = C.make_building(lay, hm, "fuel_tank", fx, fz, fx + 18.0, fz + 18.0, _build_fuel_tank_depot,
                            zone=2, front="-z", floors=1, seed=seed + 40 + i, lod_pal=P["steel_white"], glass_pct=0)
        fuel_tanks.append(t)

    # 7. 3 Reinforced Ammo Bunkers (south-east compound)
    bunkers = []
    for i, bz in enumerate((170.0, 215.0, 260.0)):
        bk = C.make_building(lay, hm, "warehouse", 130.0, bz, 162.0, bz + 22.0, _build_bunker,
                             zone=2, front="-z", floors=1, seed=seed + 50 + i, lod_pal=P["bunker_concrete_0"], glass_pct=0)
        bunkers.append(bk)

    # 8. Radar Dome (high security north compound)
    radar = C.make_building(lay, hm, "atc_tower", 135.0, -90.0, 159.0, -66.0, _build_radar_dome,
                            zone=2, front="-x", floors=2, seed=seed + 60, lod_pal=P["steel_white"], glass_pct=0)

    # 9. Perimeter Watchtowers (6 around base perimeter)
    wt_coords = [(-245.0, -415.0), (195.0, -415.0), (195.0, -40.0), (195.0, 40.0), (195.0, 410.0), (-245.0, 410.0)]
    for i, (wx, wz) in enumerate(wt_coords):
        C.make_building(lay, hm, "atc_tower", wx, wz, wx + 6.0, wz + 6.0, _build_watchtower,
                        zone=2, front="-z", floors=2, seed=seed + 70 + i, lod_pal=P["steel_dark_0"], glass_pct=15)

    # 10. Small Supply Village outside east gate (x: 355..455, z: -95..95)
    village_lots = [
        (360.0, -85.0, 378.0, -69.0), (392.0, -85.0, 412.0, -68.0), (424.0, -82.0, 444.0, -64.0),
        (360.0, -45.0, 380.0, -28.0), (400.0, -45.0, 422.0, -27.0),
        (362.0,  26.0, 382.0,  44.0), (398.0,  28.0, 418.0,  46.0), (430.0,  26.0, 448.0,  44.0),
        (372.0,  62.0, 394.0,  78.0), (412.0,  62.0, 434.0,  79.0),
    ]
    for i, (vx0, vz0, vx1, vz1) in enumerate(village_lots):
        C.make_building(lay, hm, "house", vx0, vz0, vx1, vz1, _build_village_house,
                        zone=3, front="-z", floors=1, seed=seed + 100 + i, lod_pal=P["desert_brick_0"], glass_pct=5)

    # 11. Props (reusing citygen prop templates: crates, barriers, vehicles)
    templates, names = C.PR.build_templates(seed)
    tmap = {n: i for i, n in enumerate(names)}
    crate_id = tmap.get("crate", 0)
    lamp_id = tmap.get("street_lamp", 0)
    # Place light poles along spine road
    for lz in range(-300, 320, 60):
        px, pz = 50.0, float(lz)
        lay.prop_inst.append((lamp_id, 1, px, hm.sample(px, pz), pz, 0.0, rng.randrange(1 << 30)))
    # Place supply crates in village & motor pool
    for (cx, cz) in [(56.0, 50.0), (56.0, 56.0), (388.0, 12.0), (394.0, 12.0), (120.0, 180.0)]:
        lay.prop_inst.append((crate_id, 2, cx, hm.sample(cx, cz), cz, rng.uniform(0, 6.28), rng.randrange(1 << 30)))

    # 12. POIs & Mission sites
    lay.add_poi("spawn_player", 18.0, 12.0, 52.0, 0.0)
    lay.add_poi("hq_terminal", 58.0, 12.0, 92.0, 0.0)
    lay.add_poi("humvee_spawn", 14.0, 12.0, 66.0, 0.0)
    lay.add_poi("vehicle_spawn", 22.0, 12.0, 80.0, 0.0)
    lay.add_poi("runway_start", -180.0, 12.05, 360.0, 0.0)
    lay.add_poi("runway_end", -180.0, 12.05, -360.0, 0.0)
    lay.add_poi("b52_parking", -180.0, 12.05, 300.0, 0.0)
    lay.add_poi("helipad", 3.0, 12.05, 153.0, 0.0)
    lay.add_poi("radar_dome", 147.0, 12.0, -78.0, 0.0)
    lay.add_poi("ammo_bunkers", 146.0, 12.0, 226.0, 0.0)
    lay.add_poi("supply_village", 400.0, 12.0, 0.0, 0.0)

    lay.add_mission_site(2, radar.id, 147.0, 12.0, -78.0)
    lay.add_mission_site(2, bunkers[1].id, 146.0, 12.0, 226.0)
    lay.add_mission_site(2, atc.id, -16.0, 12.0, -60.0)
    lay.add_mission_site(2, hq.id, 80.0, 12.0, 93.0)

    map_meta = {
        "schema_version": 1,
        "id": "desert_base",
        "display_name": "Desert Military Base",
        "description": "1.2 km arid airbase surrounded by dunes and wadis: 4 hangars, radar dome, fuel depot, 3 ammo bunkers, and supply village.",
        "size_meters": 1200,
        "difficulty": "Easy",
        "generator": "mapgen_desert 1.0",
        "seed": seed,
        "spawn_pos": [18.0, 12.0, 52.0],
        "spawn_heading": 0.0,
        "time_of_day": 15.5,
        "weather": "desert_dust",
        "sea_level": -50.0,
        "has_water": False,
        "desert_sand": True,
        "ambient_audio": "desert",
        "preview_image": "preview.ppm",
        "allowed_tools": ["explosives", "rocket", "rifle", "wrecking_ball", "car_launcher", "hammer"],
        "allowed_vehicles": ["humvee", "bm21", "yukon", "savana"],
        "allowed_aircraft": ["p51d", "f16c", "b52h"],
        "tips": [
            "Desert sand deforms under boots, Humvee tyres, and aircraft wheels.",
            "Destroy the Radar Dome and Ammo Bunkers, or launch a P-51D / F-16C from the 800 m runway.",
            "Grabbing the encrypted flight recorder triggers the base alarm — have a Humvee parked outside!"
        ],
        "pois": [
            {"name": n, "pos": [x, y, z], "yaw": yaw} for (n, x, y, z, yaw) in lay.pois
        ],
        "medals": {
            "gold_seconds": 150.0,
            "silver_seconds": 270.0,
            "bronze_seconds": 480.0
        },
        "objectives": [
            {
                "id": "desert_destroy_radar",
                "title": "Destroy Radar Dome",
                "description": "Demolish the north-east airbase radar dome.",
                "type": "destroy_target",
                "optional": False,
                "target_pos": [147.0, 18.0, -78.0],
                "target_radius": 24.0,
                "target_building_id": radar.id,
                "target_tons": 45.0,
                "reward_money": 2500,
                "reward_xp": 240
            },
            {
                "id": "desert_destroy_bunkers",
                "title": "Demolish Ammo Bunkers",
                "description": "Breach and destroy the reinforced ammunition bunkers in the south-east compound.",
                "type": "destroy_tonnage",
                "optional": False,
                "target_pos": [146.0, 14.0, 226.0],
                "target_radius": 75.0,
                "target_tons": 60.0,
                "reward_money": 3000,
                "reward_xp": 280
            },
            {
                "id": "desert_steal_recorder",
                "title": "Steal Flight Recorder & Escape",
                "description": "Retrieve the classified flight recorder near the ATC tower and escape to the supply village before the alarm expires.",
                "type": "steal_extract",
                "optional": False,
                "target_pos": [-2.0, 12.0, -60.0],
                "target_radius": 10.0,
                "exit_pos": [395.0, 12.0, 0.0],
                "exit_radius": 22.0,
                "alarm_seconds": 75.0,
                "alarm_guards": 6,
                "reward_money": 3500,
                "reward_xp": 320
            },
            {
                "id": "desert_bonus_clear_guards",
                "title": "Bonus: Clear Perimeter Patrol",
                "description": "Eliminate hostile guards patrolling the base barracks.",
                "type": "clear_enemies",
                "optional": True,
                "target_pos": [85.0, 12.0, -140.0],
                "target_radius": 90.0,
                "target_count": 5,
                "reward_money": 1800,
                "reward_xp": 180
            }
        ]
    }

    errors, _ = C.validate_map(lay, hm, map_meta["objectives"], log=log)
    if errors:
        raise RuntimeError(f"Desert Military Base validation failed with {len(errors)} error(s)")
    C.write_map_world(out_dir, map_meta, hm, lay, templates, "mapgen_desert 1.0", seed, log=log)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=2081)
    args = ap.parse_args()
    generate(os.path.abspath(args.out), seed=args.seed)


if __name__ == "__main__":
    main()
