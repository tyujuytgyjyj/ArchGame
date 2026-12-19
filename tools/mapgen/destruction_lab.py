#!/usr/bin/env python3
"""ArchGame Structural Destruction Laboratory (DEVELOPMENT BUILD ONLY).

A huge, flat, empty test range for the structural / destruction systems, in the spirit of the large
flat test areas of vehicle-physics sandboxes: stable ground, nothing in the way, a plain horizon, and
well separated test zones with plenty of room around every structure.

    centre   a 20-storey reinforced-concrete tower (the structural destruction benchmark)
    zone A   material samples (12 materials, wall panels of the same size)
    zone B   structural elements (columns, beams, portal frames, slabs, bridges, cantilevers)
    zone C   explosions (structures of different materials on rings around a blast pad)
    zone D   impacts (target walls of graded thickness, a column row for ramming, a long run-up lane)
    zone E   progressive collapse (regular frames with known load paths, a bearing-wall block)
    zone F   debris (rubble sources, an empty catch pad, stacked blocks)

The output goes to dev_maps/destruction_lab/ - NOT to maps/. Release packaging never copies dev_maps/
(see tools/package/package_build.py, which also verifies this), and the engine only scans dev_maps/
when it was started as the Development edition.

Scale: the engine's native 12.5 cm voxel (see docs/ARCHITECTURE.md for why not 10 cm). All dimensions
below are in voxels (8 per metre) unless the name ends in _m.

Usage: python3 tools/mapgen/destruction_lab.py --out dev_maps/destruction_lab [--only-tower]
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
VOXEL = C.VOXEL            # 0.125 m
U = int(round(1.0 / VOXEL))  # voxels per metre (8)
GROUND = 4.0               # flat plateau height (m)
SEA_LEVEL = -40.0          # far below the plateau: no water anywhere in the lab
MAP_SIZE = 2048.0


# ================================================================== geometry helpers ==
def make_building_fine(lay, hm, kind, x0, z0, x1, z1, builder_fn, zone=1, front="-z", floors=1, seed=1,
                       found_depth=2.0, lod_pal=None, glass_pct=10, lod_height=None):
    """Like common.make_building but designed directly on the 12.5 cm engine grid (no 2x upscale), so
    mullions, door leaves and partitions can be one voxel (12.5 cm) thin."""
    dv = VOXEL
    base_y = round(hm.sample(0.5 * (x0 + x1), 0.5 * (z0 + z1)) / dv) * dv
    found_y = round((hm.min_in_rect(x0, z0, x1, z1) - found_depth) / dv) * dv
    sx = max(4, int(round((x1 - x0) / dv)))
    sz = max(4, int(round((z1 - z0) / dv)))
    base_vy = max(2, int(round((base_y - found_y) / dv)))
    bb = C.BoxBuilder()
    bb.box(0, 0, 0, sx, base_vy, sz, P["foundation_0"])           # footing / raft down to found_y
    builder_fn(bb, sx, sz, base_vy)
    ops = bb.finish()
    if len(ops) == 0:
        raise ValueError(f"empty building ops for kind={kind}")
    top_vy = int(ops[:, 4].max()) if lod_height is None else lod_height
    pal = lod_pal if lod_pal is not None else P["concrete_mid_0"]
    lod = [(0, base_vy, 0, sx, top_vy, sz, pal, glass_pct)]
    bid = len(lay.buildings)
    spec = C.BuildingSpec(id=bid, kind=kind, zone=zone, front=front, x0=x0, z0=z0, x1=x1, z1=z1,
                          base_y=base_y, found_y=found_y, floors=floors, seed=seed, ops=ops, lod=lod)
    lay.buildings.append(spec)
    return spec


def place(lay, hm, cx, cz, w_m, d_m, fn, kind="warehouse", floors=1, pal=None, zone=3, front="-z", seed=1,
          glass_pct=0, found_depth=1.0):
    """Centre a (w_m x d_m) metre building footprint on (cx, cz)."""
    x0, z0 = cx - w_m / 2.0, cz - d_m / 2.0
    return make_building_fine(lay, hm, kind, x0, z0, x0 + w_m, z0 + d_m, fn, zone=zone, front=front, floors=floors,
                              seed=seed, lod_pal=pal if pal is not None else P["concrete_mid_0"],
                              glass_pct=glass_pct, found_depth=found_depth)


# ===================================================================== THE TOWER ======
# 20 storeys x 3.25 m (26 voxels) = 65 m; body 36 m x 28 m on a 6 m x 7 m column grid.
FH = 26                      # floor-to-floor (voxels): 3.25 m
TS = 2                       # slab thickness: 25 cm
N_FLOORS = 20
BX, BZ = 288, 224            # body: 36 m x 28 m
MARGIN = 16                  # 2 m plinth margin around the body (the balconies project into it)
XS = [0, 48, 96, 144, 192, 240, 288]     # column lines (6 m bays)
ZS = [0, 56, 112, 168, 224]              # column lines (7 m bays)
CORE = (112, 80, 176, 144)               # x0, z0, x1, z1 of the structural core (8 m x 8 m)
WALL = 3                                 # core wall: 37.5 cm
DOOR_W, DOOR_H = 9, 17                   # 1.1 m x 2.1 m


def _col_size(f):
    return 8 if f < 7 else (7 if f < 14 else 6)       # 1.00 m -> 0.875 m -> 0.75 m


def build_tower(bb, sx, sz, by):
    """Local voxel coordinates; the body starts at (MARGIN, MARGIN) and by = ground level."""
    ox, oz = MARGIN, MARGIN

    def b(x0, y0, z0, x1, y1, z1, pal):
        bb.box(ox + x0, y0, oz + z0, ox + x1, y1, oz + z1, pal)

    top = by + N_FLOORS * FH                    # roof slab bottom
    cx0, cz0, cx1, cz1 = CORE
    rc, rc1 = P["rebar_concrete_0"], P["rebar_concrete_1"]
    rng = random.Random(7)

    # ---- structural frame -------------------------------------------------------------
    for f in range(N_FLOORS + 1):
        fy = by + f * FH
        # slab, with the core cut out (the shafts run through the building)
        for (x0, z0, x1, z1) in ((0, 0, BX, cz0), (0, cz1, BX, BZ), (0, cz0, cx0, cz1), (cx1, cz0, BX, cz1)):
            b(x0, fy, z0, x1, fy + TS, z1, rc)
        if f == 0:
            b(cx0, fy, cz0, cx1, fy + TS, cz1, rc)               # ground slab closes the core
        else:
            b(147, fy, cz0 + WALL, 173, fy + TS, 88, rc)         # stair landing strip inside the core
        if f == N_FLOORS:
            b(cx0, fy, cz0, 147, fy + TS, cz1, rc)               # machine-room floor over the lifts (the stair stays open to the penthouse)
    for f in range(N_FLOORS):
        fy = by + f * FH
        cs = _col_size(f)
        for xi in XS:
            for zi in ZS:
                if cx0 <= xi < cx1 and cz0 <= zi < cz1:
                    continue                                       # the core replaces this column
                x0 = min(max(xi - cs // 2, 0), BX - cs)
                z0 = min(max(zi - cs // 2, 0), BZ - cs)
                b(x0, fy, z0, x0 + cs, fy + FH + TS, z0 + cs, rc1 if f < 7 else rc)
    # beams under every slab (0.5 m wide, 0.5 m deep) along the column lines
    for f in range(1, N_FLOORS + 1):
        fy = by + f * FH
        for zi in ZS:
            z0 = min(max(zi - 2, 0), BZ - 4)
            if cz0 <= zi < cz1:
                b(0, fy - 4, z0, cx0, fy, z0 + 4, rc)
                b(cx1, fy - 4, z0, BX, fy, z0 + 4, rc)
            else:
                b(0, fy - 4, z0, BX, fy, z0 + 4, rc)
        for xi in XS:
            x0 = min(max(xi - 2, 0), BX - 4)
            if cx0 <= xi < cx1:
                b(x0, fy - 4, 0, x0 + 4, fy, cz0, rc)
                b(x0, fy - 4, cz1, x0 + 4, fy, BZ, rc)
            else:
                b(x0, fy - 4, 0, x0 + 4, fy, BZ, rc)

    # ---- the core: walls, lift shafts, stair, service shaft ---------------------------------
    b(cx0, by, cz0, cx1, top + TS, cz0 + WALL, rc)                 # south wall (z low)
    b(cx0, by, cz1 - WALL, cx1, top + TS, cz1, rc)                 # north wall
    b(cx0, by, cz0, cx0 + WALL, top + TS, cz1, rc)                 # west wall
    b(cx1 - WALL, by, cz0, cx1, top + TS, cz1, rc)                 # east wall
    b(143, by, cz0, 145, top + TS, cz1, rc)                        # wall between lifts and stair
    b(cx0, by, 109, 143, top + TS, 111, rc)                        # wall between the two lift shafts
    b(145, by, 126, cx1, top + TS, 128, rc)                        # stair | service shaft divider (beyond the landing)
    for f in range(N_FLOORS):
        fy = by + f * FH
        base = fy + TS
        # lift doors (steel doors in the west wall), stair door and a service door
        for (z0, z1) in ((89, 103), (117, 131)):
            bb.box(ox + cx0, base, oz + z0, ox + cx0 + WALL, base + 19, oz + z1, 0)
            b(cx0 + 1, base, z0, cx0 + 2, base + 19, z1, P["sheet_grey_1"])
        bb.box(ox + 150, base, oz + cz0, ox + 164, base + DOOR_H, oz + cz0 + WALL, 0)
        b(150, base, cz0 + 1, 164, base + DOOR_H, cz0 + 2, P["wood_dark_1"])
        bb.box(ox + cx1 - WALL, base, oz + 114, ox + cx1, base + DOOR_H, oz + 123, 0)         # door from the mid landing
        b(cx1 - 2, base, 114, cx1 - 1, base + DOOR_H, 123, P["sheet_grey_2"])
        # switchback stair: flight A climbs +z on x 147..159, a landing, flight B climbs -z on x 160..172
        for k in range(13):
            b(147, base, 88 + 2 * k, 159, base + 1 + k, 90 + 2 * k, rc1)               # flight A, 12.5 cm rise / 25 cm run
            b(160, base, 112 - 2 * k, 172, base + 14 + k, 114 - 2 * k, rc1)             # flight B (starts on the landing)
        b(147, base, 114, 173, base + 13, 126, rc1)                                      # mid landing

    # ---- interior: ring corridor + 12 rooms on every office floor ----------------------------
    plaster, door = P["plaster_white_0"], P["wood_light_0"]

    def wall_x(xfix, z0, z1, fy, doors):
        base = fy + TS
        h1 = fy + FH
        segs, cur = [], z0
        for dz in sorted(doors):
            segs.append((cur, dz))
            cur = dz + DOOR_W
        segs.append((cur, z1))
        for (a, c) in segs:
            if c > a:
                b(xfix, base, a, xfix + 1, h1, c, plaster)
        for dz in doors:
            b(xfix, base + DOOR_H, dz, xfix + 1, h1, dz + DOOR_W, plaster)       # lintel
            b(xfix, base, dz, xfix + 1, base + DOOR_H, dz + DOOR_W, door)        # door leaf (wood)

    def wall_z(zfix, x0, x1, fy, doors):
        base = fy + TS
        h1 = fy + FH
        segs, cur = [], x0
        for dx in sorted(doors):
            segs.append((cur, dx))
            cur = dx + DOOR_W
        segs.append((cur, x1))
        for (a, c) in segs:
            if c > a:
                b(a, base, zfix, c, h1, zfix + 1, plaster)
        for dx in doors:
            b(dx, base + DOOR_H, zfix, dx + DOOR_W, h1, zfix + 1, plaster)
            b(dx, base, zfix, dx + DOOR_W, base + DOOR_H, zfix + 1, door)

    for f in range(1, N_FLOORS):
        fy = by + f * FH
        wall_x(93, 2, BZ - 2, fy, [30, 81, 132, 190])         # west ring wall (+ corner doors)
        wall_x(195, 2, BZ - 2, fy, [30, 81, 132, 190])        # east ring wall
        wall_z(61, 2, 93, fy, [45])                           # NW | W1
        wall_z(61, 93, 195, fy, [137, 150])                   # N room | ring
        wall_z(61, 195, BX - 2, fy, [233])                    # NE | E1
        wall_z(112, 2, 93, fy, [45])                          # W1 | W2
        wall_z(112, 195, BX - 2, fy, [233])                   # E1 | E2
        wall_z(163, 2, 93, fy, [45])                          # W2 | SW
        wall_z(163, 93, 195, fy, [137, 150])                  # ring | S room
        wall_z(163, 195, BX - 2, fy, [233])                   # E2 | SE
        if f == 10:                                           # mechanical floor: chillers and ducts in W1 / E1
            base = fy + TS
            for (x0, z0) in ((12, 70), (12, 92), (210, 70), (210, 92)):
                b(x0, base, z0, x0 + 40, base + 18, z0 + 16, P["sheet_grey_2"])
                b(x0 + 4, base + 18, z0 + 4, x0 + 36, base + 22, z0 + 12, P["steel_dark_0"])
        else:
            base = fy + TS
            b(20, base, 70, 60, base + 6, 74, P["wood_dark_0"])       # a desk row (wood: not structural here)

    # ---- facade: spandrel bands, steel mullions, glass ---------------------------------------
    glass_set = [P["glass_blue"], P["glass_blue"], P["glass_blue"], P["glass_blue"], P["glass_lit_warm"]]
    spand = P["plaster_white_1"]         # precast spandrel cladding: plaster = NOT load-bearing in the structural model
    mull = P["steel_dark_1"]
    louver = P["sheet_grey_1"]

    def modules(L):
        edges = list(range(0, L, 12))
        if L - edges[-1] < 6:
            edges.pop()
        return list(zip(edges, edges[1:] + [L]))

    def face(side, y0, y1, d0, d1, a, c, pal):
        """A box on one of the four faces: side 0 = z low, 1 = z high, 2 = x low, 3 = x high;
        a..c runs along the face, d0..d1 is the depth into the building."""
        if side == 0: b(a, y0, d0, c, y1, d1, pal)
        elif side == 1: b(a, y0, BZ - d1, c, y1, BZ - d0, pal)
        elif side == 2: b(d0, y0, a, d1, y1, c, pal)
        else: b(BX - d1, y0, a, BX - d0, y1, c, pal)

    for f in range(N_FLOORS):
        fy = by + f * FH
        ground = (f == 0)
        sill = fy + (TS + 2 if ground else TS + 6)      # spandrel top (ground floor: a low plinth, tall glazing)
        head = fy + FH - 2
        lou = (f == 10)                                 # mechanical floor: louvres instead of glass
        for side in range(4):
            for (m0, m1) in modules(BX if side < 2 else BZ):
                face(side, fy, sill, 0, 2, m0, m1, spand)
                face(side, head, fy + FH, 0, 2, m0, m1, spand)
                if lou:
                    face(side, sill, head, 0, 2, m0, m1, louver)
                else:
                    face(side, sill, head, 0, 2, m0, m0 + 1, mull)                       # steel mullion, 12.5 cm
                    face(side, sill, head, 1, 2, m0 + 1, m1, rng.choice(glass_set))      # glass pane, 12.5 cm
        if ground:                                      # entrance (south face, centre) and a service door (north face)
            bb.box(ox + 132, fy + TS, oz + BZ - 2, ox + 156, fy + TS + 20, oz + BZ, 0)
            bb.box(ox + 132, fy + TS, oz + 0, ox + 152, fy + TS + 20, oz + 2, 0)
            b(132, fy + TS, 0, 152, fy + TS + 20, 1, P["sheet_grey_0"])                  # roll-up service door

    # ---- balconies on the south face, floors 2..18 every other floor -------------------------
    for f in range(2, 19, 2):
        fy = by + f * FH
        for (x0, x1) in ((54, 90), (126, 162), (198, 234)):
            b(x0, fy, BZ, x1, fy + TS, BZ + 14, rc)                                  # cantilevered RC slab, 1.75 m
            b(x0, fy + TS, BZ + 13, x1, fy + TS + 8, BZ + 14, P["glass_clear"])      # glass guard
            b(x0, fy + TS, BZ, x0 + 1, fy + TS + 8, BZ + 14, P["glass_clear"])
            b(x1 - 1, fy + TS, BZ, x1, fy + TS + 8, BZ + 14, P["glass_clear"])

    # ---- roof: parapet, penthouse, plant, tank, mast ------------------------------------------
    ry = top + TS
    b(0, ry, 0, BX, ry + 8, 2, rc)
    b(0, ry, BZ - 2, BX, ry + 8, BZ, rc)
    b(0, ry, 0, 2, ry + 8, BZ, rc)
    b(BX - 2, ry, 0, BX, ry + 8, BZ, rc)
    # penthouse over the core (machine room + stair head), roof slab, door to the roof
    b(cx0, ry, cz0, cx1, ry + FH, cz0 + WALL, rc)
    b(cx0, ry, cz1 - WALL, cx1, ry + FH, cz1, rc)
    b(cx0, ry, cz0, cx0 + WALL, ry + FH, cz1, rc)
    b(cx1 - WALL, ry, cz0, cx1, ry + FH, cz1, rc)
    b(cx0, ry + FH, cz0, cx1, ry + FH + TS, cz1, rc)
    bb.box(ox + 150, ry, oz + cz0, ox + 164, ry + DOOR_H, oz + cz0 + WALL, 0)
    # rooftop plant: air handlers, cooling towers, water tank on legs, antenna mast with beacon
    for i, x0 in enumerate((16, 56, 200, 240)):
        b(x0, ry, 24, x0 + 28, ry + 14, 38, P["sheet_grey_2"])
        b(x0 + 3, ry + 14, 27, x0 + 25, ry + 17, 35, P["steel_dark_0"])
    for cxx in (30, 258):
        bb.cylinder(ox + cxx, oz + 190, 9, ry, ry + 22, P["plastic_grey"], hollow_r=6)
    for (lx, lz) in ((60, 180), (84, 180), (60, 204), (84, 204)):
        b(lx, ry, lz, lx + 3, ry + 12, lz + 3, P["steel_grey_1"])
    bb.cylinder(ox + 72, oz + 192, 16, ry + 12, ry + 32, P["steel_rust_0"], hollow_r=14)
    b(214, ry, 186, 217, ry + 96, 189, P["steel_white"])
    b(213, ry + 96, 185, 218, ry + 100, 190, P["light_red_beacon"])
    # ground floor: reception desk and lobby columns cladding (wood / plaster: non-structural)
    b(120, by + TS, 190, 180, by + TS + 9, 196, P["wood_dark_0"])


# ================================================================== test-zone builders ===
def _footing(bb, sx, sz, by, pad=P["foundation_0"]):
    pass


def sample_wall(pal, w_m=4.0, h_m=3.0, t_vox=4):
    """A free-standing wall panel of one material (zone A)."""
    def fn(bb, sx, sz, by):
        w, h = int(w_m * U), int(h_m * U)
        bb.box(0, by, 0, w, by + h, t_vox, pal)
        return by + h
    return fn


def column_frame(storeys, bays_x, bays_z, bay_m=6.0, col_vox=4, slab_t=2, storey=26, mat_col=None, mat_slab=None):
    """A regular reinforced-concrete frame: columns on a grid, a slab per level (zone E, zone B)."""
    mat_col = mat_col or P["rebar_concrete_1"]
    mat_slab = mat_slab or P["rebar_concrete_0"]
    bay = int(bay_m * U)

    def fn(bb, sx, sz, by):
        for lv in range(storeys):
            y0 = by + lv * storey
            for i in range(bays_x + 1):
                for j in range(bays_z + 1):
                    x0 = min(i * bay, sx - col_vox)
                    z0 = min(j * bay, sz - col_vox)
                    bb.box(x0, y0, z0, x0 + col_vox, y0 + storey + slab_t, z0 + col_vox, mat_col)
            bb.box(0, y0 + storey, 0, sx, y0 + storey + slab_t, sz, mat_slab)
        return by + storeys * storey + slab_t
    return fn


def brick_house(bb, sx, sz, by):
    h = 22
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_mid_0"])
    bb.hollow_box(0, by + 2, 0, sx, by + h, sz, P["brick_red_0"], wall=2)
    bb.box(sx // 2 - 4, by + 2, 0, sx // 2 + 4, by + 19, 2, 0)
    for x in (6, sx - 14):
        bb.box(x, by + 8, 0, x + 8, by + 16, 2, P["glass_clear"])
    bb.box(0, by + h, 0, sx, by + h + 2, sz, P["concrete_mid_0"])
    return by + h + 2


def bunker(bb, sx, sz, by):
    bb.hollow_box(0, by, 0, sx, by + 24, sz, P["bunker_concrete_0"], wall=6)
    bb.box(0, by + 24, 0, sx, by + 30, sz, P["rebar_concrete_0"])
    bb.box(sx // 2 - 5, by, 0, sx // 2 + 5, by + 16, 6, 0)
    return by + 30


def glass_pavilion(bb, sx, sz, by):
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_light_0"])
    for (x, z) in ((0, 0), (sx - 4, 0), (0, sz - 4), (sx - 4, sz - 4)):
        bb.box(x, by + 2, z, x + 4, by + 26, z + 4, P["steel_grey_0"])
    bb.box(0, by + 26, 0, sx, by + 28, sz, P["steel_grey_0"])
    bb.box(4, by + 2, 0, sx - 4, by + 26, 1, P["glass_clear"])
    bb.box(4, by + 2, sz - 1, sx - 4, by + 26, sz, P["glass_clear"])
    bb.box(0, by + 2, 4, 1, by + 26, sz - 4, P["glass_clear"])
    bb.box(sx - 1, by + 2, 4, sx, by + 26, sz - 4, P["glass_clear"])
    return by + 28


def steel_shed(bb, sx, sz, by):
    bb.box(0, by, 0, sx, by + 2, sz, P["concrete_light_0"])
    for x in range(0, sx, 24):
        for z in (0, sz - 3):
            bb.box(min(x, sx - 3), by + 2, z, min(x, sx - 3) + 3, by + 30, z + 3, P["steel_grey_1"])
    bb.box(0, by + 30, 0, sx, by + 32, sz, P["sheet_grey_0"])
    return by + 32


def beam_on_columns(span_m, rc=True):
    mat = P["rebar_concrete_0"] if rc else P["steel_grey_0"]

    def fn(bb, sx, sz, by):
        sp = int(span_m * U)
        bb.box(0, by, 0, 8, by + 26, 8, mat)
        bb.box(sp, by, 0, sp + 8, by + 26, 8, mat)
        bb.box(0, by + 26, 0, sp + 8, by + 30, 8, mat)
        return by + 30
    return fn


def slab_on_columns(bb, sx, sz, by):
    for (x, z) in ((0, 0), (sx - 6, 0), (0, sz - 6), (sx - 6, sz - 6)):
        bb.box(x, by, z, x + 6, by + 26, z + 6, P["rebar_concrete_1"])
    bb.box(0, by + 26, 0, sx, by + 28, sz, P["rebar_concrete_0"])
    return by + 28


def bridge_rc(bb, sx, sz, by):
    """30 m RC deck on two abutments and two piers (zone B)."""
    L = sx
    bb.box(0, by, 0, 16, by + 20, sz, P["rebar_concrete_1"])
    bb.box(L - 16, by, 0, L, by + 20, sz, P["rebar_concrete_1"])
    for px in (L // 3, 2 * L // 3):
        bb.box(px - 6, by, sz // 2 - 6, px + 6, by + 20, sz // 2 + 6, P["rebar_concrete_1"])
    bb.box(0, by + 20, 0, L, by + 24, sz, P["rebar_concrete_0"])
    bb.box(0, by + 24, 0, L, by + 28, 2, P["concrete_mid_0"])
    bb.box(0, by + 24, sz - 2, L, by + 28, sz, P["concrete_mid_0"])
    return by + 28


def bridge_steel(bb, sx, sz, by):
    L = sx
    for x in (0, L // 2 - 3, L - 6):
        for z in (0, sz - 6):
            bb.box(x, by, z, x + 6, by + 20, z + 6, P["steel_grey_0"])
    bb.box(0, by + 20, 0, L, by + 22, sz, P["steel_grey_1"])
    return by + 22


def cantilever_slab(bb, sx, sz, by):
    """A wall with a cantilevered slab (the support to remove is the wall)."""
    bb.box(0, by, 0, sx, by + 40, 6, P["rebar_concrete_1"])
    bb.box(0, by + 40, 0, sx, by + 42, 6 + 24, P["rebar_concrete_0"])
    return by + 42


def transfer_frame(bb, sx, sz, by):
    """Four storeys on a transfer girder over a gap in the ground-floor columns (zone E)."""
    bay = 48
    for i in range(4):
        for j in range(2):
            if i == 2 and j == 0:
                continue
            bb.box(i * bay, by, j * bay, i * bay + 6, by + 26, j * bay + 6, P["rebar_concrete_1"])
    bb.box(0, by + 26, 0, 3 * bay + 6, by + 30, 6, P["rebar_concrete_1"])
    bb.box(0, by + 26, 0, 3 * bay + 6, by + 28, bay + 6, P["rebar_concrete_0"])
    for lv in range(1, 4):
        y0 = by + 28 + (lv - 1) * 26
        for i in range(4):
            for j in range(2):
                bb.box(i * bay, y0, j * bay, i * bay + 6, y0 + 26, j * bay + 6, P["rebar_concrete_1"])
        bb.box(0, y0 + 26, 0, 3 * bay + 6, y0 + 28, bay + 6, P["rebar_concrete_0"])
    return by + 28 + 3 * 26


def bearing_wall_block(bb, sx, sz, by):
    """5 storeys of brick bearing walls with concrete floors (zone E)."""
    for lv in range(5):
        y0 = by + lv * 26
        bb.hollow_box(0, y0, 0, sx, y0 + 24, sz, P["brick_brown_0"], wall=3)
        bb.box(0, y0 + 24, 0, sx, y0 + 26, sz, P["concrete_mid_0"])
        bb.box(sx // 2 - 1, y0, 0, sx // 2 + 2, y0 + 24, sz, P["brick_brown_1"])
        bb.box(6, y0 + 4, 0, 14, y0 + 18, 3, P["glass_clear"])
    return by + 5 * 26


def block_pile(nx, ny, nz, size_vox=8, gap=1, pal=None):
    """Stacked loose 1 m cubes (zone F); a 1-voxel gap keeps every cube its own piece."""
    pal = pal or P["concrete_light_0"]

    def fn(bb, sx, sz, by):
        step = size_vox + gap
        for k in range(ny):
            for i in range(nx - (k % 2)):
                for j in range(nz - (k % 2)):
                    off = (k % 2) * (step // 2)
                    bb.box(off + i * step, by + k * step, off + j * step, off + i * step + size_vox,
                           by + k * step + size_vox, off + j * step + size_vox, pal)
        return by + ny * step
    return fn


def silo(bb, sx, sz, by):
    r = sx // 2 - 1
    bb.cylinder(sx // 2, sz // 2, r, by, by + 80, P["rebar_concrete_0"], hollow_r=r - 3)
    bb.cylinder(sx // 2, sz // 2, r, by + 80, by + 83, P["rebar_concrete_0"])
    return by + 83


# ===================================================================== map assembly ======
def build_terrain():
    hm = C.CustomHeightmap(size_m=MAP_SIZE, spacing=2.0, sea_level=SEA_LEVEL, default_surf=C.SURF_ASPHALT)
    hm.h[:] = GROUND                       # perfectly flat
    hm.surf[:] = C.SURF_ASPHALT
    return hm


ZONES = {
    "A": ("Material Testing", -240.0, 0.0, 120.0),
    "B": ("Structural Testing", -240.0, 200.0, 120.0),
    "C": ("Explosion Testing", 240.0, 0.0, 120.0),
    "D": ("Impact Testing", 240.0, -200.0, 120.0),
    "E": ("Progressive Collapse Testing", -240.0, -200.0, 120.0),
    "F": ("Debris Testing", 0.0, -260.0, 120.0),
}


def paint_zone_pads(hm):
    for key, (name, cx, cz, half) in ZONES.items():
        hm.paint_rect(cx - half, cz - half, cx + half, cz + half, C.SURF_PLAZA)
    hm.paint_rect(-40.0, -40.0, 40.0, 40.0, C.SURF_PLAZA)               # the tower's plaza


def generate(out_dir, seed=4242, log=print, only_tower=False):
    rng = random.Random(seed)
    hm = build_terrain()
    lay = C.MapLayout()
    paint_zone_pads(hm)

    # roads: an east-west avenue south of the tower and two north-south spines for vehicle tests
    lay.add_road(C.ROAD_AVENUE, "x", -400.0, 110.0, 400.0, 110.0, 12.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_AVENUE, "z", -120.0, -380.0, -120.0, 380.0, 12.0, hm, surf=C.SURF_ASPHALT)
    lay.add_road(C.ROAD_AVENUE, "z", 120.0, -380.0, 120.0, 380.0, 12.0, hm, surf=C.SURF_ASPHALT)
    hm.paint_rect(-40.0, -40.0, 40.0, 40.0, C.SURF_PLAZA)

    # ---------------------------------------------------------------- the 20-storey tower
    x0, z0 = -(BX + 2 * MARGIN) / 16.0, -(BZ + 2 * MARGIN) / 16.0          # footprint (m), centred
    tower = make_building_fine(lay, hm, "tower", x0, z0, x0 + (BX + 2 * MARGIN) / 8.0, z0 + (BZ + 2 * MARGIN) / 8.0,
                               build_tower, zone=0, front="+z", floors=N_FLOORS, seed=seed,
                               found_depth=2.0, lod_pal=P["glass_blue"], glass_pct=70)
    log(f"tower #{tower.id}: {len(tower.ops)} box ops")

    if not only_tower:
        # ---- zone A: material samples (4 m x 3 m panels, 12 materials, 8 m apart)
        _, ax, az, _ = ZONES["A"]
        mats = [("reinforced_concrete", P["rebar_concrete_0"], 4), ("concrete", P["concrete_mid_0"], 4),
                ("brick", P["brick_red_0"], 4), ("stone", P["granite_dark_0"], 4),
                ("steel", P["steel_grey_0"], 2), ("aluminium", P["sheet_grey_0"], 2),
                ("wood", P["wood_light_0"], 3), ("glass", P["glass_clear"], 1),
                ("drywall", P["plaster_white_0"], 2), ("asphalt", P["asphalt"], 4),
                ("soil", P["soil_0"], 6), ("plastic", P["plastic_grey"], 3)]
        for i, (name, pal, t) in enumerate(mats):
            col, row = i % 4, i // 4
            cx = ax - 36.0 + col * 24.0
            cz = az - 28.0 + row * 28.0
            place(lay, hm, cx, cz, 4.0, 0.2 + t / 8.0, sample_wall(pal, 4.0, 3.0, t), pal=pal, seed=seed + i)
            lay.add_poi(f"mat_{name}", cx, GROUND, cz + 6.0, 0.0)

        # ---- zone B: structural elements
        _, bx, bz, _ = ZONES["B"]
        place(lay, hm, bx - 80.0, bz - 70.0, 1.5, 1.5, lambda bb, sx, sz, by: (bb.box(0, by, 0, sx, by + 96, sz, P["rebar_concrete_1"]), by + 96)[1], seed=seed + 20)   # lone 1.5 m column, 12 m
        place(lay, hm, bx - 50.0, bz - 70.0, 12.0, 1.5, beam_on_columns(10.0, True), seed=seed + 21)
        place(lay, hm, bx - 10.0, bz - 70.0, 12.0, 1.5, beam_on_columns(10.0, False), pal=P["steel_grey_0"], seed=seed + 22)
        place(lay, hm, bx + 40.0, bz - 70.0, 10.0, 10.0, slab_on_columns, seed=seed + 23)
        place(lay, hm, bx - 40.0, bz - 20.0, 34.0, 8.0, bridge_rc, kind="bridge", seed=seed + 24)
        place(lay, hm, bx + 20.0, bz - 20.0, 34.0, 8.0, bridge_steel, kind="bridge", pal=P["steel_grey_1"], seed=seed + 25)
        place(lay, hm, bx - 50.0, bz + 30.0, 14.0, 9.0, cantilever_slab, seed=seed + 26)
        place(lay, hm, bx + 10.0, bz + 30.0, 8.0, 8.0, column_frame(2, 1, 1), seed=seed + 27)
        place(lay, hm, bx + 40.0, bz + 30.0, 8.0, 8.0, column_frame(2, 1, 1, mat_col=P["steel_grey_0"]), seed=seed + 28)
        lay.add_poi("zone_b_structural", bx, GROUND, bz + 70.0, 180.0)

        # ---- zone C: explosions - structures on rings 15 / 30 / 60 m around the blast pad
        _, ex, ez, _ = ZONES["C"]
        ring = [(15.0, 0, brick_house, 7.0, 6.0, P["brick_red_0"]), (15.0, 90, bunker, 6.0, 6.0, P["bunker_concrete_0"]),
                (15.0, 180, glass_pavilion, 6.0, 6.0, P["glass_clear"]), (15.0, 270, steel_shed, 8.0, 6.0, P["steel_grey_1"]),
                (32.0, 45, brick_house, 7.0, 6.0, P["brick_red_0"]), (32.0, 135, bunker, 6.0, 6.0, P["bunker_concrete_0"]),
                (32.0, 225, glass_pavilion, 6.0, 6.0, P["glass_clear"]), (32.0, 315, steel_shed, 8.0, 6.0, P["steel_grey_1"]),
                (60.0, 20, brick_house, 7.0, 6.0, P["brick_red_0"]), (60.0, 110, bunker, 6.0, 6.0, P["bunker_concrete_0"]),
                (60.0, 200, glass_pavilion, 6.0, 6.0, P["glass_clear"]), (60.0, 290, steel_shed, 8.0, 6.0, P["steel_grey_1"])]
        for i, (rad, deg, fn, w, d, pal) in enumerate(ring):
            cx = ex + rad * math.cos(math.radians(deg))
            cz = ez + rad * math.sin(math.radians(deg))
            place(lay, hm, cx, cz, w, d, fn, pal=pal, seed=seed + 40 + i, glass_pct=15)
        lay.add_poi("blast_pad", ex, GROUND, ez, 0.0)

        # ---- zone D: impact targets - walls of graded thickness in a row, a column row, a run-up lane
        _, dx, dz, _ = ZONES["D"]
        thick = [("rc", P["rebar_concrete_0"]), ("conc", P["concrete_mid_0"]), ("brick", P["brick_red_0"]), ("steel", P["steel_grey_0"])]
        for r, (nm, pal) in enumerate(thick):
            for c, t in enumerate((2, 4, 8)):                                       # 0.25 / 0.5 / 1.0 m
                place(lay, hm, dx - 30.0 + c * 14.0, dz - 36.0 + r * 16.0, 8.0, t / 8.0 + 0.2, sample_wall(pal, 8.0, 4.0, t),
                      pal=pal, seed=seed + 70 + r * 3 + c)
        for i in range(6):                                                           # a row of columns to ram
            place(lay, hm, dx - 30.0 + i * 12.0, dz + 40.0, 1.0, 1.0,
                  lambda bb, sx, sz, by: (bb.box(0, by, 0, sx, by + 80, sz, P["rebar_concrete_1"]), by + 80)[1], seed=seed + 90 + i)
        lay.add_poi("impact_lane_start", dx, GROUND, dz + 100.0, 0.0)

        # ---- zone E: progressive collapse
        _, ex2, ez2, _ = ZONES["E"]
        place(lay, hm, ex2 - 60.0, ez2 - 40.0, 13.0, 13.0, column_frame(3, 2, 2, mat_col=P["rebar_concrete_1"]), kind="office", floors=3, seed=seed + 110)
        place(lay, hm, ex2 - 20.0, ez2 - 40.0, 13.0, 13.0, column_frame(6, 2, 2), kind="office", floors=6, seed=seed + 111)
        place(lay, hm, ex2 + 30.0, ez2 - 40.0, 19.0, 13.0, column_frame(10, 3, 2), kind="office", floors=10, seed=seed + 112)
        place(lay, hm, ex2 - 60.0, ez2 + 20.0, 20.0, 13.0, transfer_frame, kind="office", floors=4, seed=seed + 113)
        place(lay, hm, ex2 - 20.0, ez2 + 20.0, 12.0, 10.0, bearing_wall_block, kind="apartment", floors=5, seed=seed + 114)
        place(lay, hm, ex2 + 30.0, ez2 + 20.0, 13.0, 13.0, column_frame(1, 2, 2, mat_slab=P["rebar_concrete_0"]), seed=seed + 115)
        lay.add_poi("collapse_frames", ex2, GROUND, ez2 + 80.0, 180.0)

        # ---- zone F: debris
        _, fx, fz, _ = ZONES["F"]
        place(lay, hm, fx - 60.0, fz - 40.0, 9.0, 9.0, block_pile(8, 6, 8), seed=seed + 130)
        place(lay, hm, fx - 20.0, fz - 40.0, 9.0, 9.0, block_pile(8, 6, 8, pal=P["brick_red_0"]), seed=seed + 131)
        place(lay, hm, fx + 20.0, fz - 40.0, 9.0, 9.0, block_pile(8, 6, 8, pal=P["rebar_concrete_0"]), seed=seed + 132)
        place(lay, hm, fx + 60.0, fz - 40.0, 8.0, 8.0, silo, seed=seed + 133)
        lay.add_poi("debris_catch_pad", fx, GROUND, fz + 40.0, 180.0)

    # ---- spawn + zone teleports
    lay.add_poi("spawn_player", 0.0, GROUND, 70.0, 180.0)
    lay.add_poi("tower_south", 0.0, GROUND, 24.0, 180.0)
    lay.add_poi("tower_roof_view", 0.0, GROUND + 70.0, 40.0, 180.0)
    for key, (name, cx, cz, half) in ZONES.items():
        lay.add_poi(f"zone_{key.lower()}", cx, GROUND, cz + half - 20.0, 180.0)

    map_meta = {
        "schema_version": 1,
        "id": "destruction_lab",
        "display_name": "ArchGame Structural Destruction Laboratory",
        "description": "Development test range: a 20-storey reinforced-concrete tower, six test zones (materials, structure, "
                       "explosions, impacts, progressive collapse, debris) on a huge flat plain.",
        "dev_only": True,
        "hidden": False,
        "size_meters": int(MAP_SIZE),
        "difficulty": "Laboratory",
        "generator": "mapgen_destruction_lab 1.0",
        "seed": seed,
        "spawn_pos": [0.0, GROUND, 70.0],
        "spawn_heading": 180.0,
        "time_of_day": 12.0,
        "weather": "clear",
        "sea_level": SEA_LEVEL,
        "has_water": False,
        "desert_sand": False,
        "ambient_audio": "desert",
        "preview_image": "preview.ppm",
        "allowed_tools": ["explosives", "rocket", "rifle", "wrecking_ball", "car_launcher", "hammer", "hose", "extinguisher"],
        "allowed_vehicles": ["humvee", "bm21", "yukon", "savana"],
        "allowed_aircraft": ["p51d", "f16c", "b52h"],
        "tips": ["Development laboratory: not part of the released game.",
                 "Zones A-F surround the tower; the roads connect them."],
        "pois": [{"name": n, "pos": [x, y, z], "yaw": yaw} for (n, x, y, z, yaw) in lay.pois],
        "medals": {"gold_seconds": 900.0, "silver_seconds": 1500.0, "bronze_seconds": 2400.0},
        "objectives": [],
    }
    errors, _ = C.validate_map(lay, hm, map_meta["objectives"], log=log)
    if errors:
        raise RuntimeError(f"destruction lab validation failed with {len(errors)} error(s)")
    C.write_map_world(out_dir, map_meta, hm, lay, [], "mapgen_destruction_lab 1.0", seed, log=log)
    return tower


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=4242)
    ap.add_argument("--only-tower", action="store_true", help="just the tower (fast iteration)")
    args = ap.parse_args()
    generate(os.path.abspath(args.out), seed=args.seed, only_tower=args.only_tower)


if __name__ == "__main__":
    main()
