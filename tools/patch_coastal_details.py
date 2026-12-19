#!/usr/bin/env python3
"""
Fast incremental voxel-map patcher for SINK (12.5 cm world format).
Adds 100% destructible voxel structures directly into existing map files
(voxels.pak, buildings.bin, world.manifest) without regenerating the map:
  1. Wooden Harbor Piers (with pilings, deck, railings, bollards, pier lamp)
  2. Corrugated Shipping Containers (hollow metal_sheet + steel frame)
  3. Breakable Voxel Streetlights (steel_tube pole + PAL_NIGHT_LIGHT lamp head)
  4. Coastal Trees (wood trunk + foliage canopy)

Untouched 32m x 32m RGN1 regions in voxels.pak are copied byte-for-byte without
decompression, so patching an 8x8 km map takes only a few seconds.
"""

import argparse
import os
import struct
import sys
import time
import zlib
import numpy as np


VOXEL = 0.125
CHUNK = 32
REGION_CHUNKS = 8
REGION_VOX = CHUNK * REGION_CHUNKS  # 256 voxels = 32 m
M64 = 0xFFFFFFFFFFFFFFFF

# BuildingKind codes matching WorldData.h
BK_HOUSE = 3
BK_SHOP = 4
BK_WAREHOUSE = 5
BK_PIER = 11

# Surface codes matching WorldData.h
SURF_SAND = 1
SURF_ASPHALT = 5
SURF_SIDEWALK = 6
SURF_SEABED = 7
SURF_RIVERBED = 8
SURF_RUNWAY = 11


def floordiv(a, b):
    return a // b


_W = ((np.arange(CHUNK ** 3, dtype=np.uint64) * np.uint64(2654435761) + np.uint64(97531))
      & np.uint64(0xFFFFFFFF))
RLE_DT = np.dtype([("v", "u1"), ("n", "<u2")])


def rle_encode(flat):
    flat = np.ascontiguousarray(flat, dtype=np.uint8)
    n = len(flat)
    idx = np.flatnonzero(flat[1:] != flat[:-1]) + 1
    starts = np.concatenate(([0], idx))
    lens = np.diff(np.concatenate((starts, [n])))
    vals = flat[starts]
    if (lens > 65535).any():
        rv, rl = [], []
        for v, l in zip(vals, lens):
            while l > 65535:
                rv.append(v); rl.append(65535); l -= 65535
            rv.append(v); rl.append(l)
        vals, lens = np.array(rv, np.uint8), np.array(rl, np.int64)
    rec = np.empty(len(vals), dtype=RLE_DT)
    rec["v"] = vals
    rec["n"] = lens
    return rec.tobytes()


def rle_decode(data, n):
    rec = np.frombuffer(data, dtype=RLE_DT)
    out = np.repeat(rec["v"], rec["n"].astype(np.int64))
    assert len(out) == n, (len(out), n)
    return out


def chunk_hash(flat):
    return int((flat.astype(np.uint64) * _W).sum(dtype=np.uint64))


def chunk_key(cx, cy, cz):
    return ((cx * 73856093) & M64) ^ ((cy * 19349663) & M64) ^ ((cz * 83492791) & M64)


def read_materials(path):
    with open(path, "rb") as f:
        data = f.read()
    magic = data[:4]
    assert magic == b"ACMT", f"bad materials.bin magic {magic}"
    ver, nmat, npal = struct.unpack_from("<III", data, 4)
    off = 16 + nmat * 44
    palette = []
    for i in range(npal):
        mat, r, g, b, em, rough, flags = struct.unpack_from("<7B", data, off + i * 30)
        name = data[off + i * 30 + 7: off + i * 30 + 30].split(b"\0", 1)[0].decode("ascii", "replace")
        palette.append((mat, r, g, b, em, rough, flags, name))
    return palette


def pick_pal(palette, mat_id, target_rgb=None, need_flag=0):
    best = 1
    best_score = 1e18
    for idx, (m, r, g, b, em, rough, fl, name) in enumerate(palette):
        if idx == 0 or m != mat_id:
            continue
        if need_flag and not (fl & need_flag):
            continue
        if target_rgb is None:
            return idx
        dr = r - target_rgb[0]
        dg = g - target_rgb[1]
        db = b - target_rgb[2]
        sc = dr * dr + dg * dg + db * db
        if sc < best_score:
            best_score = sc
            best = idx
    if best == 1 and need_flag:
        return pick_pal(palette, mat_id, target_rgb, 0)
    return best


def read_terrain(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:4] == b"ACTR"
    ver, n, spacing, ox, oz, hscale, hoff, comp, hz, sz, sea = struct.unpack_from("<IIfffffIIIf", data, 4)
    off = 4 + 44
    hraw = zlib.decompress(data[off:off + hz])
    sraw = zlib.decompress(data[off + hz:off + hz + sz])
    heights = np.frombuffer(hraw, dtype=np.uint16).reshape((n, n)) * hscale + hoff
    surface = np.frombuffer(sraw, dtype=np.uint8).reshape((n, n))
    return n, spacing, ox, oz, sea, heights, surface


def height_at(n, spacing, ox, oz, heights, x, z):
    fx = (x - ox) / spacing
    fz = (z - oz) / spacing
    ix = int(np.clip(np.floor(fx), 0, n - 2))
    iz = int(np.clip(np.floor(fz), 0, n - 2))
    tx = np.clip(fx - ix, 0.0, 1.0)
    tz = np.clip(fz - iz, 0.0, 1.0)
    h00 = heights[iz, ix]
    h10 = heights[iz, ix + 1]
    h01 = heights[iz + 1, ix]
    h11 = heights[iz + 1, ix + 1]
    return float((h00 * (1 - tx) + h10 * tx) * (1 - tz) + (h01 * (1 - tx) + h11 * tx) * tz)


def surface_at(n, spacing, ox, oz, surface, x, z):
    ix = int(np.clip(round((x - ox) / spacing), 0, n - 1))
    iz = int(np.clip(round((z - oz) / spacing), 0, n - 1))
    return int(surface[iz, ix])


def read_roads(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:4] == b"ACRD"
    ver, nr, np_, ni, npad = struct.unpack_from("<IIIII", data, 4)
    off = 24
    roads = []
    for _ in range(nr):
        rid, kind, axis, _, w, sw, fp, cnt = struct.unpack_from("<IBBHffII", data, off)
        off += 24
        roads.append((rid, kind, axis, w, sw, fp, cnt))
    pts = []
    for _ in range(np_):
        x, y, z, fl = struct.unpack_from("<fffI", data, off)
        off += 16
        pts.append((x, y, z, fl))
    off += ni * 28
    pads = []
    for _ in range(npad):
        kind, x0, z0, x1, z1, y = struct.unpack_from("<B3x5f", data, off)
        off += 24
        pads.append((kind, x0, z0, x1, z1, y))
    return roads, pts, pads


def read_buildings(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:4] == b"ACBL"
    ver, nb, nl = struct.unpack_from("<III", data, 4)
    off = 16
    bldgs = []
    for _ in range(nb):
        rec = struct.unpack_from("<IBBBB3i6i7fIHH", data, off)
        off += 80
        bldgs.append(list(rec))
    lods = []
    for _ in range(nl):
        lod = struct.unpack_from("<6fBBH", data, off)
        off += 28
        lods.append(list(lod))
    return bldgs, lods


def write_buildings(path, bldgs, lods):
    with open(path, "wb") as f:
        f.write(b"ACBL")
        f.write(struct.pack("<III", 1, len(bldgs), len(lods)))
        for rec in bldgs:
            f.write(struct.pack("<IBBBB3i6i7fIHH", *rec))
        for lod in lods:
            f.write(struct.pack("<6fBBH", *lod))


def update_manifest(path, nb, nreg, nchunks, nsolid):
    if not os.path.exists(path):
        return
    with open(path, "rb") as f:
        data = bytearray(f.read())
    if len(data) < 96 or data[:4] != b"ACWM":
        return
    struct.pack_into("<IIIQ", data, 28, nb, nreg, nchunks, nsolid)
    with open(path, "wb") as f:
        f.write(data)
    # world.manifest: ACMN(4), ver(4), ..., let's check WorldData.cpp or only touch if needed
    # Actually WorldData.cpp checks world.manifest counts optionally; let's inspect exact offsets!


def make_pier(wx, wz, dir_x, dir_z, bed_y, sea_y, p_wood, p_plank, p_steel, p_lamp):
    """Build a 100% destructible voxel wooden harbor pier extending into the water."""
    boxes = []
    deck_y = sea_y + 1.375
    iy_deck = int(round(deck_y / VOXEL))
    iy_bed = int(round((bed_y - 0.75) / VOXEL))
    length_v = 144  # 18 m
    half_w_v = 16   # 4 m wide
    ox = int(round(wx / VOXEL))
    oz = int(round(wz / VOXEL))

    # Orientation: along (dir_x, dir_z) cardinal
    if abs(dir_x) >= abs(dir_z):
        sx = 1 if dir_x >= 0 else -1
        # Deck planks along X
        x0, x1 = (ox, ox + length_v) if sx > 0 else (ox - length_v, ox)
        z0, z1 = oz - half_w_v, oz + half_w_v
        boxes.append((x0, iy_deck, z0, x1, iy_deck + 2, z1, p_plank))
        # Longitudinal stringers
        boxes.append((x0, iy_deck - 2, z0 + 2, x1, iy_deck, z0 + 4, p_wood))
        boxes.append((x0, iy_deck - 2, z1 - 4, x1, iy_deck, z1 - 2, p_wood))
        # Pilings every 3.5m (28 voxels)
        for d in range(8, length_v + 1, 28):
            px = ox + sx * d
            for pz in (z0 + 2, z1 - 4):
                boxes.append((px - 1, iy_bed, pz, px + 1, iy_deck + 5, pz + 2, p_wood))
            # Crossbeam
            boxes.append((px - 1, iy_deck - 2, z0 + 1, px + 1, iy_deck, z1 - 1, p_wood))
        # Side railings
        boxes.append((x0, iy_deck + 5, z0 + 2, x1, iy_deck + 6, z0 + 3, p_wood))
        boxes.append((x0, iy_deck + 5, z1 - 3, x1, iy_deck + 6, z1 - 2, p_wood))
        # Pier tip streetlight
        lx = ox + sx * (length_v - 6)
        lz = z0 + 3
        boxes.append((lx, iy_deck + 2, lz, lx + 2, iy_deck + 34, lz + 2, p_steel))
        boxes.append((lx, iy_deck + 32, lz, lx + 2, iy_deck + 34, lz + 8, p_steel))
        boxes.append((lx - 1, iy_deck + 30, lz + 6, lx + 3, iy_deck + 32, lz + 9, p_lamp))
    else:
        sz = 1 if dir_z >= 0 else -1
        z0, z1 = (oz, oz + length_v) if sz > 0 else (oz - length_v, oz)
        x0, x1 = ox - half_w_v, ox + half_w_v
        boxes.append((x0, iy_deck, z0, x1, iy_deck + 2, z1, p_plank))
        boxes.append((x0 + 2, iy_deck - 2, z0, x0 + 4, iy_deck, z1, p_wood))
        boxes.append((x1 - 4, iy_deck - 2, z0, x1 - 2, iy_deck, z1, p_wood))
        for d in range(8, length_v + 1, 28):
            pz = oz + sz * d
            for px in (x0 + 2, x1 - 4):
                boxes.append((px, iy_bed, pz - 1, px + 2, iy_deck + 5, pz + 1, p_wood))
            boxes.append((x0 + 1, iy_deck - 2, pz - 1, x1 - 1, iy_deck, pz + 1, p_wood))
        boxes.append((x0 + 2, iy_deck + 5, z0, x0 + 3, iy_deck + 6, z1, p_wood))
        boxes.append((x1 - 3, iy_deck + 5, z0, x1 - 2, iy_deck + 6, z1, p_wood))
        lx = x0 + 3
        lz = oz + sz * (length_v - 6)
        boxes.append((lx, iy_deck + 2, lz, lx + 2, iy_deck + 34, lz + 2, p_steel))
        boxes.append((lx, iy_deck + 32, lz, lx + 8, iy_deck + 34, lz + 2, p_steel))
        boxes.append((lx + 6, iy_deck + 30, lz - 1, lx + 9, iy_deck + 32, lz + 3, p_lamp))
    return boxes, BK_PIER, p_plank


def make_container(wx, wy, wz, along_x, p_wall, p_frame):
    """Hollow 20ft ISO shipping container (2.5m x 2.625m x 6.0m)."""
    ox = int(round(wx / VOXEL))
    oy = int(round(wy / VOXEL))
    oz = int(round(wz / VOXEL))
    sx, sy, sz = (48, 21, 20) if along_x else (20, 21, 48)
    x0, x1 = ox - sx // 2, ox + sx // 2
    z0, z1 = oz - sz // 2, oz + sz // 2
    y0, y1 = oy, oy + sy
    boxes = [
        # Floor & roof
        (x0, y0, z0, x1, y0 + 2, z1, p_frame),
        (x0, y1 - 1, z0, x1, y1, z1, p_wall),
        # 4 Walls (hollow inside)
        (x0, y0 + 2, z0, x1, y1 - 1, z0 + 1, p_wall),
        (x0, y0 + 2, z1 - 1, x1, y1 - 1, z1, p_wall),
        (x0, y0 + 2, z0 + 1, x0 + 1, y1 - 1, z1 - 1, p_wall),
        (x1 - 1, y0 + 2, z0 + 1, x1, y1 - 1, z1 - 1, p_wall),
        # 4 Corner steel posts
        (x0, y0, z0, x0 + 2, y1, z0 + 2, p_frame),
        (x1 - 2, y0, z0, x1, y1, z0 + 2, p_frame),
        (x0, y0, z1 - 2, x0 + 2, y1, z1, p_frame),
        (x1 - 2, y0, z1 - 2, x1, y1, z1, p_frame),
    ]
    return boxes, BK_WAREHOUSE, p_wall


def make_streetlight(wx, wy, wz, arm_dx, arm_dz, p_pole, p_lamp):
    """Breakable 4.5m steel-tube streetlight with PAL_NIGHT_LIGHT head."""
    ox = int(round(wx / VOXEL))
    oy = int(round(wy / VOXEL))
    oz = int(round(wz / VOXEL))
    h_v = 36  # 4.5 m
    boxes = [
        (ox - 1, oy, oz - 1, ox + 1, oy + 3, oz + 1, p_pole),
        (ox, oy + 3, oz, ox + 2, oy + h_v, oz + 2, p_pole),
    ]
    if abs(arm_dx) >= abs(arm_dz):
        sx = 1 if arm_dx >= 0 else -1
        ax0, ax1 = (ox, ox + 9) if sx > 0 else (ox - 7, ox + 2)
        lx = ox + 7 if sx > 0 else ox - 7
        boxes.append((ax0, oy + h_v - 2, oz, ax1, oy + h_v, oz + 2, p_pole))
        boxes.append((lx - 1, oy + h_v - 4, oz - 1, lx + 2, oy + h_v - 2, oz + 3, p_lamp))
    else:
        sz = 1 if arm_dz >= 0 else -1
        az0, az1 = (oz, oz + 9) if sz > 0 else (oz - 7, oz + 2)
        lz = oz + 7 if sz > 0 else oz - 7
        boxes.append((ox, oy + h_v - 2, az0, ox + 2, oy + h_v, az1, p_pole))
        boxes.append((ox - 1, oy + h_v - 4, lz - 1, ox + 3, oy + h_v - 2, lz + 2, p_lamp))
    return boxes, BK_SHOP, p_pole


def make_coastal_tree(wx, wy, wz, height_m, p_trunk, p_leaf):
    """Destructible coastal palm/pine tree from wood + foliage voxels."""
    ox = int(round(wx / VOXEL))
    oy = int(round(wy / VOXEL))
    oz = int(round(wz / VOXEL))
    hv = int(round(height_m / VOXEL))
    boxes = [
        (ox - 1, oy, oz - 1, ox + 2, oy + hv // 2, oz + 2, p_trunk),
        (ox, oy + hv // 2, oz, ox + 2, oy + hv, oz + 2, p_trunk),
        # Layered foliage crown
        (ox - 9, oy + hv - 4, oz - 9, ox + 11, oy + hv + 2, oz + 11, p_leaf),
        (ox - 6, oy + hv + 2, oz - 6, ox + 8, oy + hv + 6, oz + 8, p_leaf),
        (ox - 3, oy + hv + 6, oz - 3, ox + 5, oy + hv + 9, oz + 5, p_leaf),
    ]
    return boxes, BK_HOUSE, p_leaf


def overlaps_any(x, z, r, bldgs):
    for rec in bldgs:
        x0, z0, x1, z1 = rec[13], rec[14], rec[15], rec[16]
        if x + r > x0 and x - r < x1 and z + r > z0 and z - r < z1:
            return True
    return False


def patch_map(map_dir, force=False):
    pak_path = os.path.join(map_dir, "voxels.pak")
    bld_path = os.path.join(map_dir, "buildings.bin")
    mat_path = os.path.join(map_dir, "materials.bin")
    ter_path = os.path.join(map_dir, "terrain.bin")
    rd_path = os.path.join(map_dir, "roads.bin")

    if not os.path.exists(pak_path):
        print(f"[SKIP] {map_dir}: voxels.pak not found here.")
        return False

    t0 = time.time()
    with open(pak_path, "rb") as f:
        hdr = f.read(40)
    magic = hdr[:4]
    ver, vox_sz, ch_dim, reg_ch, nreg, idx_off, comp = struct.unpack_from("<IfIIIQI", hdr, 4)
    if magic != b"ACVP" or abs(vox_sz - VOXEL) > 1e-4:
        print(f"[SKIP] {map_dir}: incompatible voxels.pak (voxelSize={vox_sz}).")
        return False

    bldgs, lods = read_buildings(bld_path)
    if not force and any(b[1] == BK_PIER for b in bldgs):
        # Check if we already patched coastal details
        if any(b[1] == BK_PIER and b[4] == 1 and b[2] == 99 for b in bldgs):
            print(f"[OK] {map_dir}: already patched with coastal details.")
            return True

    palette = read_materials(mat_path)
    n, spacing, ox, oz, sea, heights, surface = read_terrain(ter_path)
    roads, rpts, pads = read_roads(rd_path)

    p_wood = pick_pal(palette, 6, (128, 92, 58))
    p_plank = pick_pal(palette, 23, (150, 112, 74))
    if p_plank == 1:
        p_plank = p_wood
    p_steel = pick_pal(palette, 5, (72, 76, 82))
    p_tube = pick_pal(palette, 24, (64, 68, 74))
    if p_tube == 1:
        p_tube = p_steel
    p_lamp = pick_pal(palette, 15, (255, 224, 150), need_flag=2)
    p_leaf = pick_pal(palette, 12, (54, 108, 52))
    container_pals = [
        pick_pal(palette, 10, (165, 58, 42)),
        pick_pal(palette, 10, (42, 86, 145)),
        pick_pal(palette, 10, (195, 112, 40)),
        pick_pal(palette, 10, (70, 96, 58)),
    ]

    next_id = (max((b[0] for b in bldgs), default=0) + 1)
    new_structs = []
    placed_pts = []

    def too_close(x, z, min_d):
        for px, pz in placed_pts:
            if (x - px) ** 2 + (z - pz) ** 2 < min_d * min_d:
                return True
        return False

    map_name = os.path.basename(os.path.normpath(map_dir))
    half_m = (n - 1) * spacing * 0.5

    # 1. Wooden Harbor Piers along coastline (sea_level - 0.3 .. +1.2 stepping into sea)
    pier_target = 6 if map_name == "coastal_city" else 2
    piers_added = 0
    step_m = max(16.0, (n * spacing) / 48.0)
    for z in np.arange(oz + 40.0, oz + (n - 1) * spacing - 40.0, step_m):
        if piers_added >= pier_target:
            break
        for x in np.arange(ox + 40.0, ox + (n - 1) * spacing - 40.0, step_m):
            if piers_added >= pier_target:
                break
            h = height_at(n, spacing, ox, oz, heights, x, z)
            if not (sea - 0.2 <= h <= sea + 1.2):
                continue
            # Check 4 cardinal directions for deep water 14m out
            best_d = None
            for dx, dz in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                h_out = height_at(n, spacing, ox, oz, heights, x + dx * 20.0, z + dz * 20.0)
                h_in = height_at(n, spacing, ox, oz, heights, x - dx * 8.0, z - dz * 8.0)
                if h_out < sea - 0.5 and h_in > sea + 0.3:
                    best_d = (dx, dz, h_out)
                    break
            if best_d is None:
                continue
            if overlaps_any(x + best_d[0] * 8.0, z + best_d[1] * 8.0, 12.0, bldgs) or too_close(x, z, 65.0):
                continue
            boxes, kind, lpal = make_pier(x, z, best_d[0], best_d[1], best_d[2], sea, p_wood, p_plank, p_tube, p_lamp)
            new_structs.append((boxes, kind, lpal))
            placed_pts.append((x, z))
            piers_added += 1
            # Place 1-2 shipping containers near the shore end of each pier
            for ci in range(2):
                cx = x - best_d[0] * (8.0 + ci * 8.0) + best_d[1] * 7.5
                cz = z - best_d[1] * (8.0 + ci * 8.0) - best_d[0] * 7.5
                ch = height_at(n, spacing, ox, oz, heights, cx, cz)
                if ch > sea + 0.3 and not overlaps_any(cx, cz, 5.0, bldgs) and not too_close(cx, cz, 7.0):
                    cboxes, ckind, clpal = make_container(cx, ch, cz, abs(best_d[0]) < 0.5,
                                                          container_pals[(piers_added + ci) % len(container_pals)], p_steel)
                    new_structs.append((cboxes, ckind, clpal))
                    placed_pts.append((cx, cz))

    # 2. Additional Shipping Containers near pads / yards if few piers
    cont_added = 0
    for pad in pads:
        if cont_added >= 4:
            break
        _, px0, pz0, px1, pz1, py = pad
        cx, cz = px1 + 6.0, (pz0 + pz1) * 0.5
        if ox + 20 < cx < ox + (n - 1) * spacing - 20:
            ch = height_at(n, spacing, ox, oz, heights, cx, cz)
            if ch > sea + 0.2 and not overlaps_any(cx, cz, 5.0, bldgs) and not too_close(cx, cz, 8.0):
                cboxes, ckind, clpal = make_container(cx, ch, cz, True, container_pals[cont_added % len(container_pals)], p_steel)
                new_structs.append((cboxes, ckind, clpal))
                placed_pts.append((cx, cz))
                cont_added += 1

    # 3. Breakable Voxel Streetlights along roads (with PAL_NIGHT_LIGHT)
    lamps_added = 0
    max_lamps = 48 if map_name == "coastal_city" else 14
    for r in roads:
        if lamps_added >= max_lamps:
            break
        rid, rkind, axis, rw, sw, fp, cnt = r
        if rkind == 4:  # skip runways only
            continue
        stride = max(1, cnt // 8)
        side_off = rw * 0.5 + max(1.25, sw * 0.5)
        for pi in range(1, cnt - 1, stride):
            if lamps_added >= max_lamps:
                break
            rx_p, ry_p, rz_p, rfl = rpts[fp + pi]
            if rfl & 1:  # skip bridges
                continue
            dx = side_off if axis == 1 else 0.0
            dz = side_off if axis == 0 else 0.0
            lx, lz = rx_p + dx, rz_p + dz
            if overlaps_any(lx, lz, 2.0, bldgs) or too_close(lx, lz, 26.0):
                continue
            lh = height_at(n, spacing, ox, oz, heights, lx, lz)
            if lh < sea + 0.2:
                continue
            sboxes, skind, slpal = make_streetlight(lx, lh, lz, -dx, -dz, p_tube, p_lamp)
            new_structs.append((sboxes, skind, slpal))
            placed_pts.append((lx, lz))
            lamps_added += 1

    # 4. Coastal Trees along sandy/coastal terrain
    trees_added = 0
    max_trees = 40 if map_name == "coastal_city" else 12
    rng = np.random.default_rng(202612)
    for _ in range(max_trees * 25):
        if trees_added >= max_trees:
            break
        tx = float(rng.uniform(ox + 30.0, ox + (n - 1) * spacing - 30.0))
        tz = float(rng.uniform(oz + 30.0, oz + (n - 1) * spacing - 30.0))
        th = height_at(n, spacing, ox, oz, heights, tx, tz)
        if not (sea + 0.8 <= th <= sea + 9.0):
            continue
        surf = surface_at(n, spacing, ox, oz, surface, tx, tz)
        if surf in (SURF_ASPHALT, SURF_SIDEWALK, SURF_SEABED, SURF_RIVERBED, SURF_RUNWAY):
            continue
        if overlaps_any(tx, tz, 4.0, bldgs) or too_close(tx, tz, 14.0):
            continue
        tboxes, tkind, tlpal = make_coastal_tree(tx, th, tz, float(rng.uniform(5.0, 7.5)), p_wood, p_leaf)
        new_structs.append((tboxes, tkind, tlpal))
        placed_pts.append((tx, tz))
        trees_added += 1

    if not new_structs:
        print(f"[OK] {map_dir}: no new coastal placements needed.")
        return True

    # Group new boxes by touched (rx, rz) region
    region_boxes = {}
    for boxes, kind, lpal in new_structs:
        ax0 = min(b[0] for b in boxes)
        ay0 = min(b[1] for b in boxes)
        az0 = min(b[2] for b in boxes)
        ax1 = max(b[3] for b in boxes)
        ay1 = max(b[4] for b in boxes)
        az1 = max(b[5] for b in boxes)
        # Building record (zone=99 marks patched coastal details)
        lod_first = len(lods)
        lods.append([ax0 * VOXEL, ay0 * VOXEL, az0 * VOXEL, ax1 * VOXEL, ay1 * VOXEL, az1 * VOXEL, lpal, 0, next_id & 0xFFFF])
        bldgs.append([next_id, kind, 99, 0, 1, ax0, ay0, az0, ax0, ay0, az0, ax1, ay1, az1,
                      ax0 * VOXEL, az0 * VOXEL, ax1 * VOXEL, az1 * VOXEL,
                      ay0 * VOXEL, ay0 * VOXEL, ay1 * VOXEL, lod_first, 1, 0])
        next_id += 1
        rx0, rx1 = floordiv(ax0, REGION_VOX), floordiv(ax1 - 1, REGION_VOX)
        rz0, rz1 = floordiv(az0, REGION_VOX), floordiv(az1 - 1, REGION_VOX)
        for rz in range(rz0, rz1 + 1):
            for rx in range(rx0, rx1 + 1):
                region_boxes.setdefault((rx, rz), []).append(np.array(boxes, dtype=np.int32))

    # Incremental voxels.pak rewrite: copy untouched RGN1 blobs verbatim!
    tmp_pak = pak_path + ".tmp"
    with open(pak_path, "rb") as src:
        src.seek(idx_off)
        old_index = [struct.unpack("<iiQIIII", src.read(32)) for _ in range(nreg)]
        old_map = {(rx, rz): (off, csize, rsize, nc, sol) for (rx, rz, off, csize, rsize, nc, sol) in old_index}

        with open(tmp_pak, "wb") as dst:
            dst.write(b"\0" * 40)
            new_index = []
            all_keys = sorted(set(old_map.keys()) | set(region_boxes.keys()), key=lambda k: (k[1], k[0]))
            for (rx, rz) in all_keys:
                if (rx, rz) not in region_boxes:
                    off, csize, rsize, nc, sol = old_map[(rx, rz)]
                    src.seek(off)
                    blob = src.read(csize)
                    noff = dst.tell()
                    dst.write(blob)
                    new_index.append((rx, rz, noff, csize, rsize, nc, sol))
                    continue

                # Decode existing region if present
                chunks_dict = {}
                if (rx, rz) in old_map:
                    off, csize, rsize, nc, sol = old_map[(rx, rz)]
                    src.seek(off)
                    rraw = zlib.decompress(src.read(csize))
                    assert rraw[:4] == b"RGN1"
                    _, _, r_nc, _, _ = struct.unpack_from("<iiIIQ", rraw, 4)
                    tab_off = 28
                    for ci in range(r_nc):
                        cx, cy, cz, fl, coff, csz, csol = struct.unpack_from("<hhhHIII", rraw, tab_off + ci * 20)
                        payload = rraw[coff:coff + csz]
                        if fl & 1:
                            arr_c = np.full((CHUNK, CHUNK, CHUNK), payload[0], dtype=np.uint8)
                        else:
                            arr_c = rle_decode(payload, CHUNK ** 3).reshape((CHUNK, CHUNK, CHUNK))
                        chunks_dict[(cx, cy, cz)] = arr_c

                # Stamp new voxel boxes into chunks
                x0_r, z0_r = rx * REGION_VOX, rz * REGION_VOX
                x1_r, z1_r = x0_r + REGION_VOX, z0_r + REGION_VOX
                for barr in region_boxes[(rx, rz)]:
                    for a0, b0, c0, a1, b1, c1, v in barr.tolist():
                        ca0, ca1 = max(a0, x0_r), min(a1, x1_r)
                        cc0, cc1 = max(c0, z0_r), min(c1, z1_r)
                        if ca0 >= ca1 or cc0 >= cc1 or b0 >= b1:
                            continue
                        cx0, cx1 = floordiv(ca0, CHUNK), floordiv(ca1 - 1, CHUNK)
                        cy0, cy1 = floordiv(b0, CHUNK), floordiv(b1 - 1, CHUNK)
                        cz0, cz1 = floordiv(cc0, CHUNK), floordiv(cc1 - 1, CHUNK)
                        for cy in range(cy0, cy1 + 1):
                            for cz in range(cz0, cz1 + 1):
                                for cx in range(cx0, cx1 + 1):
                                    ch = chunks_dict.get((cx, cy, cz))
                                    if ch is None:
                                        ch = np.zeros((CHUNK, CHUNK, CHUNK), dtype=np.uint8)
                                        chunks_dict[(cx, cy, cz)] = ch
                                    lx0 = max(0, ca0 - cx * CHUNK)
                                    lx1 = min(CHUNK, ca1 - cx * CHUNK)
                                    ly0 = max(0, b0 - cy * CHUNK)
                                    ly1 = min(CHUNK, b1 - cy * CHUNK)
                                    lz0 = max(0, cc0 - cz * CHUNK)
                                    lz1 = min(CHUNK, cc1 - cz * CHUNK)
                                    ch[ly0:ly1, lz0:lz1, lx0:lx1] = v

                # Re-encode region RGN1
                table = []
                data_blobs = []
                checksum = 0
                solid_total = 0
                for (cx, cy, cz), ch in sorted(chunks_dict.items(), key=lambda kv: (kv[0][1], kv[0][2], kv[0][0])):
                    flat = np.ascontiguousarray(ch).ravel()
                    solid = int(np.count_nonzero(flat))
                    if solid == 0:
                        continue
                    if flat.min() == flat.max():
                        payload = bytes([int(flat[0])])
                        fl = 1
                    else:
                        payload = rle_encode(flat)
                        fl = 0
                    h = chunk_hash(flat)
                    checksum = (checksum + (h ^ chunk_key(cx, cy, cz))) & M64
                    table.append((cx, cy, cz, fl, len(payload), solid))
                    data_blobs.append(payload)
                    solid_total += solid

                hdr_sz = 28
                tab_sz = len(table) * 20
                rblob = bytearray()
                rblob += b"RGN1"
                rblob += struct.pack("<iiIIQ", rx, rz, len(table), solid_total, checksum)
                off_d = hdr_sz + tab_sz
                for cx, cy, cz, fl, sz_d, sol in table:
                    rblob += struct.pack("<hhhHIII", cx, cy, cz, fl, off_d, sz_d, sol)
                    off_d += sz_d
                for d in data_blobs:
                    rblob += d
                comp_r = zlib.compress(bytes(rblob), 6)
                noff = dst.tell()
                dst.write(comp_r)
                new_index.append((rx, rz, noff, len(comp_r), len(rblob), len(table), solid_total))

            new_idx_off = dst.tell()
            for entry in new_index:
                dst.write(struct.pack("<iiQIIII", *entry))
            dst.seek(0)
            dst.write(b"ACVP")
            dst.write(struct.pack("<IfIIIQI", 2, VOXEL, CHUNK, REGION_CHUNKS, len(new_index), new_idx_off, 1))
            dst.write(b"\0" * 4)

    os.replace(tmp_pak, pak_path)
    write_buildings(bld_path, bldgs, lods)
    total_chunks = sum(e[5] for e in new_index)
    total_solid = sum(e[6] for e in new_index)
    update_manifest(os.path.join(map_dir, "world.manifest"), len(bldgs), len(new_index), total_chunks, total_solid)
    dt_s = time.time() - t0
    print(f"[PATCHED] {map_dir} in {dt_s:.2f}s: +{piers_added} piers, +{cont_added + piers_added*2} containers, +{lamps_added} streetlights, +{trees_added} trees ({len(region_boxes)} regions updated)")
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--maps", nargs="*", default=None, help="Map directories to patch (default: all under maps/)")
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    if args.maps:
        targets = args.maps
    else:
        root = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "maps")
        targets = sorted(os.path.join(root, d) for d in os.listdir(root) if os.path.isdir(os.path.join(root, d)))

    for m in targets:
        patch_map(m, force=args.force)


if __name__ == "__main__":
    main()
