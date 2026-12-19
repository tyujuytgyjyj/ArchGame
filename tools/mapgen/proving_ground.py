#!/usr/bin/env python3
"""Proving Ground (2 km) - the hidden tutorial map of ArchGame (Phase 11).

Generated procedurally (deterministic for a seed). Not listed in Map Select ("hidden": true): the
game opens it for the first-launch tutorial and for "Replay Tutorial".

Stations, south to north (the curriculum's order):
- Movement yard: low walls, a ramp, a climbing block and crate stacks to run, jump and fly over.
- Weapons range: three brick target houses for C4, rockets, the rifle, the wrecking ball, the car
  launcher and the hammer.
- Demolition pavilion: a heavy two-storey block on three exposed concrete columns - two along the
  west edge, one (painted yellow) in the middle of the east edge. The yellow column carries half the
  block: take it out and the block tips over its west columns and comes down.
- Test pool: a concrete basin (7 x 7 m inside, 0.75 m deep, so a player can see and spray over the
  rim) with one red brick wall - fill it with the hose, then blow the brick wall and watch it drain.
- Airstrip: a 1.92 km runway across the middle of the map; three aerial rings on one circuit an
  arcade fighter flies on mouse aim alone (650 m turns round the east and west apexes, the leg
  between out over the open sea) that brings it back onto final for the same runway.
- Coastal shore pad: a concrete pad at the waterline for the weather and sea commands.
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
GROUND = 6.0          # plateau height (m)
SEA_LEVEL = 0.0


def build_terrain(seed):
    hm = C.CustomHeightmap(size_m=2048.0, spacing=2.0, sea_level=SEA_LEVEL, default_surf=C.SURF_GRASS)
    X, Z = hm.grid_xz()
    rng = np.random.default_rng(seed)
    phase = rng.uniform(0, 6.28, 3)
    # gentle meadow undulation on the plateau
    meadow = 0.6 * np.sin(X * 0.021 + phase[0]) * np.cos(Z * 0.017 + phase[1]) + 0.3 * np.sin((X - Z) * 0.043 + phase[2])
    # the coast: plateau until z = 190, a sandy beach down to the waterline at ~z = 235, seabed beyond
    t = np.clip((Z - 190.0) / 70.0, 0.0, 1.0)
    beach = GROUND - (GROUND + 2.5) * (t * t * (3 - 2 * t))
    seabed = np.where(Z > 260.0, -2.5 - np.clip((Z - 260.0) * 0.06, 0.0, 9.0), 0.0)
    h = np.where(Z < 190.0, GROUND + meadow, beach) + seabed
    # low hills along the west and east edges (frame the field)
    edge = np.clip((np.abs(X) - 990.0) / 34.0, 0.0, 1.0)
    h = h + 16.0 * edge ** 2 * (Z < 200.0)
    hm.h = h.astype(np.float32)
    hm.surf[:] = C.SURF_GRASS
    hm.surf[Z > 192.0] = C.SURF_SAND
    hm.surf[Z > 245.0] = C.SURF_SEABED
    # flat stations
    hm.flatten_rect(-130.0, -420.0, 130.0, -180.0, GROUND, blend=20.0)          # yard, range, pavilion, pool
    hm.flatten_rect(-1030.0, 10.0, 1030.0, 70.0, GROUND, blend=20.0)            # airstrip + overruns to the map edge
    hm.flatten_rect(-60.0, -420.0, 60.0, 10.0, GROUND, blend=16.0)              # taxi lane south -> airstrip
    hm.flatten_rect(-90.0, -170.0, -10.0, -90.0, GROUND, blend=14.0)            # destructible B-52H tarmac
    hm.paint_rect(-120.0, -340.0, 120.0, -250.0, C.SURF_DIRT)                   # movement yard
    hm.flatten_rect(-22.0, 200.0, 22.0, 222.0, 1.4, blend=6.0, surf=C.SURF_PLAZA)   # shore pad at the water
    return hm


# ----------------------------------------------------------------- structures --
def _yard_wall(bb, sx, sz, by):
    """A 1 m vault wall (2 courses of block)."""
    bb.box(0, by, 0, sx, by + 4, sz, P["concrete_light_0"])
    return by + 4


def _yard_ramp(bb, sx, sz, by):
    """A ramp rising along +z to a 2.5 m deck, then a drop."""
    steps = sz - 8
    for k in range(steps):
        h = max(1, int(round(10 * (k + 1) / steps)))
        bb.box(0, by, k, sx, by + h, k + 1, P["concrete_mid_0"])
    bb.box(0, by, steps, sx, by + 10, sz, P["concrete_mid_0"])
    return by + 10


def _yard_block(bb, sx, sz, by):
    """A 3 m climbing block with a step on one side."""
    bb.box(0, by, 0, sx, by + 12, sz, P["concrete_dark_0"])
    bb.box(0, by, -0, 6, by + 5, sz, P["concrete_mid_0"])
    return by + 12


def _target_house(bb, sx, sz, by):
    """One-storey brick house: the target for every weapon."""
    h = 14
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    bb.hollow_box(0, by + 2, 0, sx, by + h, sz, P["brick_red_0"], wall=2)
    # a doorway and windows on the south face (-z) facing the firing line
    bb.box(sx // 2 - 3, by + 2, 0, sx // 2 + 3, by + 11, 2, 0)
    for x in (4, sx - 9):
        bb.box(x, by + 6, 0, x + 5, by + 10, 2, P["glass_clear"])
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["concrete_mid_0"])
    return by + h + 2


def _pavilion(bb, sx, sz, by):
    """A heavy two-storey block on three exposed columns: two at the west corners and one, painted
    yellow, in the middle of the east edge. Three points carry it; the yellow one takes half the
    weight, and without it the centre of mass hangs far outside the west column line."""
    col = 3          # 0.75 m square columns
    open_h = 16      # 4 m open ground storey
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])                       # ground slab
    for cz in (0, sz - col):
        bb.box(0, by + 2, cz, col, by + 2 + open_h, cz + col, P["concrete_dark_0"])
    cz = (sz - col) // 2
    bb.box(sx - col, by + 2, cz, sx, by + 2 + open_h, cz + col, P["marking_yellow"])
    y = by + 2 + open_h
    for fl in range(2):
        bb.box(0, y, 0, sx, y + 3, sz, P["rebar_concrete_0"])                   # floor slab
        bb.hollow_box(0, y + 3, 0, sx, y + 14, sz, P["concrete_light_0"], wall=2)   # heavy walls
        for x in range(5, sx - 8, 9):
            bb.box(x, y + 7, 0, x + 5, y + 11, 2, P["glass_dark"])
        y += 14
    bb.box(0, y, 0, sx, y + 3, sz, P["rebar_concrete_0"])                       # roof
    return y + 3



def _mega_pavilion_15(bb, sx, sz, by):
    """CRAZY 15-storey skyscraper perched on just THREE exposed concrete columns:
    two massive dark columns at the west corners and one bright yellow load-bearing column
    in the middle of the east edge. Blow the yellow column and the entire 15-floor tower topples!"""
    col = 5          # 1.25 m square reinforced columns
    open_h = 20      # 5.0 m tall open ground storey on 3 stilts
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])                       # ground foundation slab
    for cz in (0, sz - col):
        bb.box(0, by + 2, cz, col, by + 2 + open_h, cz + col, P["concrete_dark_0"])
    cz = (sz - col) // 2
    bb.box(sx - col, by + 2, cz, sx, by + 2 + open_h, cz + col, P["marking_yellow"])
    y = by + 2 + open_h
    for fl in range(15):
        bb.box(0, y, 0, sx, y + 2, sz, P["rebar_concrete_0"])                   # reinforced floor slab
        wall_mat = P["concrete_light_0"] if (fl % 2 == 0) else P["concrete_mid_0"]
        bb.hollow_box(0, y + 2, 0, sx, y + 12, sz, wall_mat, wall=2)            # exterior walls
        # Panoramic glass windows on all 4 facades
        for x in range(5, sx - 8, 9):
            bb.box(x, y + 5, 0, x + 5, y + 10, 2, P["glass_dark"])
            bb.box(x, y + 5, sz - 2, x + 5, y + 10, sz, P["glass_dark"])
        for z in range(5, sz - 8, 9):
            bb.box(0, y + 5, z, 2, y + 10, z + 5, P["glass_dark"])
            bb.box(sx - 2, y + 5, z, sx, y + 10, z + 5, P["glass_dark"])
        y += 12
    bb.box(0, y, 0, sx, y + 3, sz, P["rebar_concrete_0"])                       # heavy roof slab
    bb.hollow_box(0, y + 3, 0, sx, y + 7, sz, P["concrete_dark_0"], wall=2)     # roof parapet
    return y + 7


def _pool(bb, sx, sz, by):
    """Concrete basin, 7 x 7 m inside, 0.75 m deep (the rim stays below a standing player's eyes, so
    the hose can be aimed into it); the east wall (+x) is red brick."""
    w = 2
    h = 3
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])                       # floor
    bb.hollow_box(0, by + 2, 0, sx, by + 2 + h, sz, P["concrete_light_0"], wall=w)
    bb.box(sx - w, by + 2, w, sx, by + 2 + h, sz - w, P["brick_red_0"])         # the wall to blow
    return by + 2 + h



def _b52_destructible(bb, sx, sz, by):
    """Full-scale 56m x 49m 100% DESTRUCTIBLE voxel B-52H Stratofortress parked on the tarmac,
    voxelized directly from the original B-52H mesh into SINK's native 25 cm destructible voxels
    with steel/aluminum fuselage, dark glass cockpit, 8 twin jet engines, and landing gear."""
    import struct
    smesh = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), "data", "aircraft", "b52h.smesh")
    if not os.path.exists(smesh):
        bb.box(4, by, 4, sx - 4, by + 16, sz - 4, P["concrete_mid_0"])
        return by + 16
    dt = np.dtype([('px','<f4'),('py','<f4'),('pz','<f4'),('nx','<f4'),('ny','<f4'),('nz','<f4'),('col','<u4')])
    parts = []
    with open(smesh, 'rb') as f:
        assert f.read(8) == b'SMESH001'
        nparts = struct.unpack('<I', f.read(4))[0]
        for _ in range(nparts):
            nv, ni = struct.unpack('<II', f.read(8))
            v = np.frombuffer(f.read(nv * 28), dtype=dt)
            idx = np.frombuffer(f.read(ni * 4), dtype='<u4').reshape(-1, 3)
            pts = np.stack([v['px'], v['py'], v['pz']], axis=1).astype(np.float32)
            parts.append((pts, idx))

    vs = 0.25
    all_mn = parts[0][0].min(axis=0)
    max_y = by + 4
    mat_body  = P["concrete_mid_0"]
    mat_dark  = P["concrete_dark_0"]
    mat_glass = P["glass_dark"]

    for pi, (pts, idx) in enumerate(parts):
        p0, p1, p2 = pts[idx[:, 0]], pts[idx[:, 1]], pts[idx[:, 2]]
        e1, e2 = p1 - p0, p2 - p0
        lmax = np.maximum(np.linalg.norm(e1, axis=1), np.linalg.norm(e2, axis=1))
        n_steps = np.minimum(24, np.maximum(1, np.ceil(lmax / 0.14).astype(np.int32)))
        samples = [p0, p1, p2, (p0 + p1 + p2) / 3.0]
        for k in np.unique(n_steps):
            if k <= 1: continue
            m = (n_steps == k)
            us, vs_b = [], []
            for i in range(k + 1):
                for j in range(k + 1 - i):
                    us.append(i / k); vs_b.append(j / k)
            us = np.array(us, dtype=np.float32)[:, None]
            vs_b = np.array(vs_b, dtype=np.float32)[:, None]
            sp = p0[m, None, :] + e1[m, None, :] * us[None, :, :] + e2[m, None, :] * vs_b[None, :, :]
            samples.append(sp.reshape(-1, 3))
        sp_all = np.concatenate(samples, axis=0)
        # Map into [0..sx-1, by..by+H, 0..sz-1]
        vx = np.clip(np.floor((sp_all[:, 0] - all_mn[0]) / vs).astype(np.int32), 0, sx - 1)
        vy = np.floor((sp_all[:, 1] - all_mn[1]) / vs).astype(np.int32) + by
        vz = np.clip(np.floor((sp_all[:, 2] - all_mn[2]) / vs).astype(np.int32), 0, sz - 1)
        coords = np.unique(np.stack([vx, vy, vz], axis=1), axis=0)
        if len(coords) > 0:
            max_y = max(max_y, int(coords[:, 1].max()) + 1)
        for x, y, z in coords:
            if pi == 1:
                mat = mat_glass
            else:
                # Darker steel for engines/gear underneath, gunship grey for upper airframe
                mat = mat_dark if (y - by < 9) else mat_body
            bb.box(int(x), int(y), int(z), int(x) + 1, int(y) + 1, int(z) + 1, mat)
    return max_y


def _shore_marker(bb, sx, sz, by):
    """Two bollards marking the shore pad."""
    bb.box(0, by, 0, sx, by + 5, sz, P["steel_yellow"])
    return by + 5


def generate(out_dir, seed=1101, log=print):
    rng = random.Random(seed)
    hm = build_terrain(seed)
    lay = C.MapLayout()

    # airstrip across the middle of the map (1.92 km: the arcade flare floats ~1 km) and a taxi lane
    lay.add_road(C.ROAD_RUNWAY, "x", -960.0, 40.0, 960.0, 40.0, 30.0, hm, surf=C.SURF_RUNWAY)
    lay.add_road(C.ROAD_TAXIWAY, "z", 0.0, -176.0, 0.0, 24.0, 12.0, hm, surf=C.SURF_ASPHALT)
    lay.pads.append(("apron", -60.0, -420.0, -10.0, -330.0, GROUND))

    # movement yard
    for i, (x0, z0) in enumerate([(-30.0, -300.0), (-10.0, -296.0), (12.0, -300.0)]):
        C.make_building(lay, hm, "warehouse", x0, z0, x0 + 8.0, z0 + 0.6, _yard_wall, zone=3, front="-z",
                        floors=1, seed=seed + i, lod_pal=P["concrete_light_0"], glass_pct=0)
    C.make_building(lay, hm, "warehouse", 40.0, -310.0, 46.0, -290.0, _yard_ramp, zone=3, front="-z",
                    floors=1, seed=seed + 5, lod_pal=P["concrete_mid_0"], glass_pct=0)
    C.make_building(lay, hm, "warehouse", 60.0, -300.0, 66.0, -294.0, _yard_block, zone=3, front="-z",
                    floors=1, seed=seed + 6, lod_pal=P["concrete_dark_0"], glass_pct=0)

    # weapons range: three target houses north of the yard
    houses = []
    for i, hx in enumerate((-50.0, -5.0, 40.0)):
        houses.append(C.make_building(lay, hm, "house", hx, -232.0, hx + 10.0, -224.0, _target_house, zone=3,
                                      front="-z", floors=1, seed=seed + 10 + i, lod_pal=P["brick_red_0"], glass_pct=8))

    # demolition pavilion (east) and test pool (west)
    pav = C.make_building(lay, hm, "office", 80.0, -236.0, 92.0, -224.0, _pavilion, zone=2, front="-z", floors=3,
                          seed=seed + 20, lod_pal=P["concrete_light_0"], glass_pct=10)
    pool = C.make_building(lay, hm, "warehouse", -110.0, -236.0, -102.0, -228.0, _pool, zone=3, front="-z", floors=1,
                           seed=seed + 21, lod_pal=P["concrete_light_0"], glass_pct=0)
    shore = []
    for i, bx in enumerate((-18.0, 16.0)):
        shore.append(C.make_building(lay, hm, "warehouse", bx, 198.0, bx + 2.0, 200.0, _shore_marker, zone=3,
                                     front="+z", floors=1, seed=seed + 30 + i, lod_pal=P["steel_yellow"], glass_pct=0))
    mega15 = C.make_building(lay, hm, "office", 104.0, -238.0, 120.0, -222.0, _mega_pavilion_15, zone=2, front="-z", floors=16,
                             seed=seed + 25, lod_pal=P["concrete_light_0"], glass_pct=22)
    b52v = C.make_building(lay, hm, "warehouse", -76.0, -155.0, -20.0, -106.0, _b52_destructible, zone=3, front="+z", floors=2,
                           seed=seed + 40, lod_pal=P["concrete_mid_0"], glass_pct=4)

    # props: crate stacks and lamps in the yard
    templates, names = C.PR.build_templates(seed)
    tmap = {n: i for i, n in enumerate(names)}
    crate_id = tmap.get("crate", 0)
    lamp_id = tmap.get("street_lamp", 0)
    for (cx, cz) in [(-46.0, -318.0), (-44.0, -318.0), (-46.0, -316.0), (28.0, -320.0), (30.0, -320.0)]:
        lay.prop_inst.append((crate_id, 2, cx, hm.sample(cx, cz), cz, rng.uniform(0, 6.28), rng.randrange(1 << 30)))
    for lz in range(-320, 30, 70):
        px, pz = 8.0, float(lz)
        lay.prop_inst.append((lamp_id, 1, px, hm.sample(px, pz), pz, 0.0, rng.randrange(1 << 30)))

    # points of interest (the tutorial's stations, the spawn, the aircraft)
    lay.add_poi("spawn_player", 0.0, GROUND, -330.0, 0.0)
    lay.add_poi("tut_yard", 0.0, GROUND, -300.0, 0.0)
    lay.add_poi("tut_range", -5.0, GROUND, -252.0, 0.0)
    lay.add_poi("tut_pavilion", 86.0, GROUND, -246.0, 0.0)
    lay.add_poi("tut_pool", -106.0, GROUND, -244.0, 0.0)
    lay.add_poi("tut_shore", 0.0, 1.4, 210.0, 0.0)
    lay.add_poi("runway_start", -940.0, GROUND, 40.0, 0.0)
    lay.add_poi("runway_end", 940.0, GROUND, 40.0, 0.0)
    lay.add_poi("b52_parking", 300.0, GROUND, 62.0, 0.0)
    # the aerial rings, on one racetrack an arcade fighter flies on mouse aim alone (650 m turns at
    # ~85 m/s): take off east, ring 1 into the right-hand turn, ring 2 at the east apex, back west out
    # over the sea, ring 3 at the west apex, and round onto final for the same runway
    lay.add_poi("tut_ring_1", 660.0, 60.0, 230.0, 0.0)
    lay.add_poi("tut_ring_2", 850.0, 80.0, 690.0, 0.0)
    lay.add_poi("tut_ring_3", -850.0, 75.0, 690.0, 0.0)

    map_meta = {
        "schema_version": 1,
        "id": "proving_ground",
        "display_name": "Proving Ground",
        "description": "Tutorial range: movement yard, weapons range, demolition pavilion, test pool, shore pad and airstrip.",
        "hidden": True,
        "size_meters": 2048,
        "difficulty": "Tutorial",
        "generator": "mapgen_proving_ground 1.0",
        "seed": seed,
        "spawn_pos": [0.0, GROUND, -330.0],
        "spawn_heading": 0.0,
        "time_of_day": 14.0,
        "weather": "clear",
        "sea_level": SEA_LEVEL,
        "has_water": True,
        "desert_sand": False,
        "ambient_audio": "coastal",
        "preview_image": "preview.ppm",
        "allowed_tools": ["explosives", "rocket", "rifle", "wrecking_ball", "car_launcher", "hammer", "hose"],
        "allowed_vehicles": ["humvee"],
        "allowed_aircraft": ["p51d", "f16c", "b52h"],
        "tips": ["The proving ground: every station of the tutorial in one place."],
        "pois": [{"name": n, "pos": [x, y, z], "yaw": yaw} for (n, x, y, z, yaw) in lay.pois],
        "medals": {"gold_seconds": 900.0, "silver_seconds": 1500.0, "bronze_seconds": 2400.0},
        "objectives": [],
    }
    errors, _ = C.validate_map(lay, hm, map_meta["objectives"], log=log)
    if errors:
        raise RuntimeError(f"Proving Ground validation failed with {len(errors)} error(s)")
    C.write_map_world(out_dir, map_meta, hm, lay, templates, "mapgen_proving_ground 1.0", seed, log=log)
    log(f"pavilion #{pav.id}, MEGA 15-FLOOR 3-PILLAR TOWER #{mega15.id}, pool #{pool.id}, target houses {[h.id for h in houses]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=1101)
    args = ap.parse_args()
    generate(os.path.abspath(args.out), seed=args.seed)


if __name__ == "__main__":
    main()
