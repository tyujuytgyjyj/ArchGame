"""DEV-ONLY Pure-Voxel Container Port Terminal (CC0 Mint.gg GLB → ArchGame Voxels).

Replaces the previous procedural djen_djen_port map completely with the downloaded
CC0 1.0 `container-port-terminal.glb` voxelized at real-world scale (0.25m design
voxel / 0.125m runtime voxel):
- Fake water slab & diorama underside are stripped 100% cleanly before voxelizing.
- Engine water (`sea_level = -1.5m`) fills the harbor basin naturally beneath the
  overhanging STS crane booms, 1.5m below the concrete quay deck (`y = 0.0m`).
- Solid 4-layer pure-voxel concrete quay extends down to the seabed (`y = -4.5m`).
- Zero random props, zero furniture, zero ICBM (`spawn_icbm: false`).
"""
import argparse
import io
import json
import os
import struct
import sys

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import common as C  # noqa: E402
import materials as M  # noqa: E402

P = C.P

# Engine vertical alignment (design voxel = 0.25m, sub = 2 -> runtime voxel = 0.125m)
VOX_M = 0.25
SEABED_Y_M = -4.5      # CustomHeightmap floor
SEA_LEVEL_M = -1.5     # Engine water surface
QUAY_TOP_Y_M = 0.0     # Concrete quay deck top (1.5m above engine water)
GROUND_VY = int(round((QUAY_TOP_Y_M - SEABED_Y_M) / VOX_M))   # 18
WATER_VY = int(round((SEA_LEVEL_M - SEABED_Y_M) / VOX_M))     # 12

# GLB source geometry constants measured from container-port-terminal.glb
DEFAULT_GLB = os.path.normpath(os.path.join(
    HERE, "..", "..", "..", "cc0_models", "container-port-terminal.glb"
))
GLB_SCALE_M = 56.0         # ~106.5m x 62.8m berth, ~43.3m tall STS crane apex
GLB_QUAY_TOP_Y = -0.320    # top surface of concrete quay deck in GLB coords
GLB_WATER_EDGE_Z = 0.055   # quay wall lip separating land (<=) from water (>)


def load_glb(path):
    """Parse single-primitive glTF 2.0 binary (.glb) with embedded baseColor texture."""
    with open(path, "rb") as f:
        data = f.read()
    magic, version, _ = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF" or version != 2:
        raise ValueError(f"Unsupported GLB header: {magic} v{version}")

    offset = 12
    gltf = None
    blob = b""
    while offset < len(data):
        clen, ctype = struct.unpack_from("<I4s", data, offset)
        offset += 8
        chunk = data[offset:offset + clen]
        offset += clen
        if ctype == b"JSON":
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == b"BIN\x00":
            blob = chunk

    def read_acc(idx):
        acc = gltf["accessors"][idx]
        bv = gltf["bufferViews"][acc["bufferView"]]
        comp = {
            5120: np.int8, 5121: np.uint8, 5122: np.int16,
            5123: np.uint16, 5125: np.uint32, 5126: np.float32,
        }[acc["componentType"]]
        ncomp = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[acc["type"]]
        start = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
        stride = bv.get("byteStride", 0)
        item_sz = np.dtype(comp).itemsize * ncomp
        if stride and stride != item_sz:
            raw = np.frombuffer(blob, dtype=np.uint8, count=stride * acc["count"], offset=start)
            return raw.reshape(acc["count"], stride)[:, :item_sz].copy().view(comp).reshape(acc["count"], ncomp)
        return np.frombuffer(blob, dtype=comp, count=acc["count"] * ncomp, offset=start).reshape(acc["count"], ncomp)

    prim = gltf["meshes"][0]["primitives"][0]
    pos = read_acc(prim["attributes"]["POSITION"]).astype(np.float32)
    uv = read_acc(prim["attributes"]["TEXCOORD_0"]).astype(np.float32)
    idx = read_acc(prim["indices"]).reshape(-1, 3).astype(np.int32)

    img_meta = gltf["images"][0]
    bv = gltf["bufferViews"][img_meta["bufferView"]]
    raw_img = blob[bv.get("byteOffset", 0):bv.get("byteOffset", 0) + bv["byteLength"]]
    tex = np.asarray(Image.open(io.BytesIO(raw_img)).convert("RGB"), dtype=np.uint8)
    return pos, uv, idx, tex


def build_palette_lut():
    """Return allowed solid opaque non-water ArchGame palette indices and RGB table."""
    skip_words = (
        "air", "unused", "water", "glass", "ice", "lava", "fire",
        "neon", "lamp", "light", "glow", "window", "leaf", "leaves",
        "grass", "moss", "bark", "skin", "carpet",
    )
    allowed_idx = []
    allowed_rgb = []
    for i, entry in enumerate(M.PALETTE):
        if i == 0 or entry is None:
            continue
        name, mat, rgb, em, rough, flags = entry
        if flags & (M.FLAG_WATER | M.FLAG_TRANSLUCENT | M.FLAG_ALWAYS_EMISSIVE | M.FLAG_NIGHT_LIGHT):
            continue
        lname = name.lower()
        if any(w in lname for w in skip_words):
            continue
        allowed_idx.append(i)
        allowed_rgb.append(rgb)
    return np.array(allowed_idx, dtype=np.uint8), np.array(allowed_rgb, dtype=np.float32)


def rgb_to_palette(rgb_arr, pal_idx, pal_rgb):
    """Map (N, 3) float32 RGB array to nearest allowed ArchGame palette index (weighted sRGB)."""
    # Weighted RGB distance approximating human perception (redmean-inspired)
    w = np.array([0.299, 0.587, 0.114], dtype=np.float32)
    out = np.empty(len(rgb_arr), dtype=np.uint8)
    bs = 65536
    for s in range(0, len(rgb_arr), bs):
        chunk = rgb_arr[s:s + bs].astype(np.float32)
        diff = chunk[:, None, :] - pal_rgb[None, :, :]
        dist = np.sum((diff * diff) * w[None, None, :], axis=2)
        best = np.argmin(dist, axis=1)
        out[s:s + bs] = pal_idx[best]
    return out


def voxelize_terminal(glb_path, scale_m=GLB_SCALE_M, log=print):
    """Voxelize container-port-terminal.glb with water & diorama base removed."""
    pos, uv, idx, tex = load_glb(glb_path)
    H, W, _ = tex.shape

    # Filter triangles: remove water slab + diorama underside base strictly by geometry
    tris_p = pos[idx]      # (T, 3, 3)
    tris_uv = uv[idx]      # (T, 3, 2)
    t_max_y = tris_p[:, :, 1].max(axis=1)
    t_min_y = tris_p[:, :, 1].min(axis=1)
    t_mean_z = tris_p[:, :, 2].mean(axis=1)
    t_max_z = tris_p[:, :, 2].max(axis=1)

    # 1) Strip water slab & underwater diorama base on the basin side (Z > 0.055)
    is_water_side_base = (t_mean_z > GLB_WATER_EDGE_Z) & (t_max_y < GLB_QUAY_TOP_Y + 0.012)
    # 2) Strip underside box bottom below quay deck (we build a real solid quay down to seabed)
    is_diorama_underside = (t_max_y < GLB_QUAY_TOP_Y - 0.025)
    # 3) Keep clean quay lip, bollards, cranes, reach stacker, containers
    keep = ~(is_water_side_base | is_diorama_underside)

    tris_p = tris_p[keep]
    tris_uv = tris_uv[keep]
    log(f"[voxelize] GLB tris kept: {len(tris_p)} / {len(idx)} "
        f"(stripped water={is_water_side_base.sum()}, underside={is_diorama_underside.sum()})")

    # Convert GLB coordinates to design voxel coordinates (0.25m)
    # Quay top GLB_QUAY_TOP_Y maps directly to design vy = GROUND_VY (y = 0.0m, 1.5m above water)
    min_x = float(tris_p[:, :, 0].min())
    max_x = float(tris_p[:, :, 0].max())
    min_z = float(tris_p[:, :, 2].min())
    max_z = float(tris_p[:, :, 2].max())

    def to_vox(p):
        vx = (p[..., 0] - min_x) * (scale_m / VOX_M)
        vy = (p[..., 1] - GLB_QUAY_TOP_Y) * (scale_m / VOX_M) + GROUND_VY
        vz = (p[..., 2] - min_z) * (scale_m / VOX_M)
        return np.stack([vx, vy, vz], axis=-1)

    tp_v = to_vox(tris_p)
    sx = int(np.ceil((max_x - min_x) * (scale_m / VOX_M))) + 4
    sy = int(np.ceil(tp_v[:, :, 1].max())) + 4
    sz = int(np.ceil((max_z - min_z) * (scale_m / VOX_M))) + 4
    log(f"[voxelize] Grid size (design 0.25m): {sx} x {sy} x {sz} "
        f"({sx*VOX_M:.1f}m x {sy*VOX_M:.1f}m x {sz*VOX_M:.1f}m)")

    # Dense barycentric surface sampling (step ~0.5 voxel -> zero holes on thin trusses!)
    e0 = np.linalg.norm(tp_v[:, 1] - tp_v[:, 0], axis=1)
    e1 = np.linalg.norm(tp_v[:, 2] - tp_v[:, 0], axis=1)
    e2 = np.linalg.norm(tp_v[:, 2] - tp_v[:, 1], axis=1)
    max_e = np.maximum(np.maximum(e0, e1), e2)
    n_steps = np.clip(np.ceil(max_e / 0.55).astype(np.int32), 1, 96)

    pal_idx, pal_rgb = build_palette_lut()

    # Accumulate voxel color votes in a dense uint8 grid + priority count
    grid = np.zeros((sy, sz, sx), dtype=np.uint8)
    best_dist = np.full((sy, sz, sx), 1e9, dtype=np.float32)

    # Group triangles by quantized n_steps buckets for super-fast vectorized sampling
    buckets = [1, 2, 3, 4, 6, 8, 12, 16, 24, 36, 48, 72, 96]
    assigned = np.zeros(len(tp_v), dtype=bool)
    total_samples = 0

    for nb in buckets:
        if nb == buckets[-1]:
            sel = ~assigned
        else:
            sel = (~assigned) & (n_steps <= nb)
        if not np.any(sel):
            continue
        assigned |= sel
        btp = tp_v[sel]
        buv = tris_uv[sel]

        # Build barycentric grid for bucket size nb
        us = []
        vs = []
        for i in range(nb + 1):
            for j in range(nb + 1 - i):
                us.append(i / nb)
                vs.append(j / nb)
        bu = np.array(us, dtype=np.float32)
        bv = np.array(vs, dtype=np.float32)
        bw = 1.0 - bu - bv

        # Chunk triangles so peak RAM stays small
        chunk_t = max(1, 250000 // len(bu))
        for cs in range(0, len(btp), chunk_t):
            cp = btp[cs:cs + chunk_t]
            cuv = buv[cs:cs + chunk_t]
            pts = (
                cp[:, 0:1, :] * bw[None, :, None]
                + cp[:, 1:2, :] * bu[None, :, None]
                + cp[:, 2:3, :] * bv[None, :, None]
            ).reshape(-1, 3)
            puv = (
                cuv[:, 0:1, :] * bw[None, :, None]
                + cuv[:, 1:2, :] * bu[None, :, None]
                + cuv[:, 2:3, :] * bv[None, :, None]
            ).reshape(-1, 2)

            ix = np.rint(pts[:, 0]).astype(np.int32)
            iy = np.rint(pts[:, 1]).astype(np.int32)
            iz = np.rint(pts[:, 2]).astype(np.int32)
            ok = (ix >= 0) & (ix < sx) & (iy >= GROUND_VY) & (iy < sy) & (iz >= 0) & (iz < sz)
            if not np.any(ok):
                continue
            ix, iy, iz = ix[ok], iy[ok], iz[ok]
            puv = puv[ok]

            tx = np.clip((puv[:, 0] % 1.0) * (W - 1), 0, W - 1).astype(np.int32)
            ty = np.clip((puv[:, 1] % 1.0) * (H - 1), 0, H - 1).astype(np.int32)
            rgb = tex[ty, tx]

            # Keep sample closest to voxel center for crisp edges
            d2 = (pts[ok, 0] - ix) ** 2 + (pts[ok, 1] - iy) ** 2 + (pts[ok, 2] - iz) ** 2
            pals = rgb_to_palette(rgb, pal_idx, pal_rgb)

            # Simple fast write: last-write for equal or better distance
            mask_better = d2 < best_dist[iy, iz, ix]
            if np.any(mask_better):
                grid[iy[mask_better], iz[mask_better], ix[mask_better]] = pals[mask_better]
                best_dist[iy[mask_better], iz[mask_better], ix[mask_better]] = d2[mask_better]
            total_samples += len(ix)

    log(f"[voxelize] Sampled {total_samples:,} surface points -> {(grid > 0).sum():,} solid structure voxels")

    # Build real solid 4-layer concrete quay slab underneath the land side (Z <= quay lip)
    quay_lip_vz = int(round((GLB_WATER_EDGE_Z - min_z) * (scale_m / VOX_M)))
    quay_lip_vz = max(1, min(sz - 1, quay_lip_vz))
    grid[0:4, :, :] = P["sand_0"] if "sand_0" in P else P["concrete_dark_0"]
    # Concrete quay wall & reclaimed foundation extending down to seabed (zero floating!)
    grid[4:10, 0:quay_lip_vz, 0:sx] = P["concrete_dark_0"]
    grid[10:16, 0:quay_lip_vz, 0:sx] = P["concrete_mid_0"]
    grid[16:GROUND_VY - 1, 0:quay_lip_vz, 0:sx] = P["concrete_light_0"]
    grid[GROUND_VY - 1:GROUND_VY, 0:quay_lip_vz, 0:sx] = P["concrete_light_1"]
    # Coping curb lip along water edge
    grid[GROUND_VY - 1:GROUND_VY + 1, quay_lip_vz - 2:quay_lip_vz, 0:sx] = P["concrete_light_2"]
    # Yellow safety hazard stripe right along the quay edge
    grid[GROUND_VY:GROUND_VY + 1, quay_lip_vz - 4:quay_lip_vz - 2, 0:sx] = P.get("asphalt_marking_yellow", P["steel_yellow"])

    # Clean floating noise below quay lip on water side (zero fake water voxels!)
    grid[4:GROUND_VY, quay_lip_vz:sz, :] = 0

    log(f"[voxelize] Final grid with solid quay & seabed: {(grid > 0).sum():,} voxels (quay_lip_vz={quay_lip_vz}, WATER_VY={WATER_VY}, GROUND_VY={GROUND_VY})")
    return grid, quay_lip_vz


def grid_to_box_ops(grid):
    """Run-length merge voxel grid along X into compact (x0,y0,z0,x1,y1,z1,pal) ops."""
    sy, sz, sx = grid.shape
    ops = []
    # Merge X runs then merge identical consecutive Z rows for huge compression
    for y in range(sy):
        sl = grid[y]  # (sz, sx)
        if not np.any(sl):
            continue
        active_rects = {}  # (x0, x1, pal) -> start_z
        next_rects = {}
        for z in range(sz):
            row = sl[z]
            next_rects.clear()
            if np.any(row):
                # Find runs in row
                changes = np.flatnonzero(row[1:] != row[:-1]) + 1
                starts = np.concatenate(([0], changes))
                ends = np.concatenate((changes, [sx]))
                for x0, x1 in zip(starts, ends):
                    pal = int(row[x0])
                    if pal == 0:
                        continue
                    key = (int(x0), int(x1), pal)
                    if key in active_rects:
                        next_rects[key] = active_rects.pop(key)
                    else:
                        next_rects[key] = z
            for (x0, x1, pal), z0 in active_rects.items():
                ops.append((x0, y, z0, x1, y + 1, z, pal))
            active_rects, next_rects = next_rects, active_rects
        for (x0, x1, pal), z0 in active_rects.items():
            ops.append((x0, y, z0, x1, y + 1, sz, pal))
    return ops


def make_terrain():
    hm = C.CustomHeightmap(size_m=512.0, spacing=2.0, sea_level=SEA_LEVEL_M, default_surf=C.SURF_SAND)
    hm.h[:] = SEABED_Y_M
    hm.surf[:] = C.SURF_SAND
    return hm


def generate(out_dir, glb_path=DEFAULT_GLB, seed=2026, log=print):
    log(f"[port-v5] Voxelizing CC0 Container Port Terminal: {glb_path}")
    grid, quay_lip_vz = voxelize_terminal(glb_path, scale_m=GLB_SCALE_M, log=log)
    sy, sz, sx = grid.shape

    # Save raw grid for instant multi-angle preview rendering
    grid_cache = os.path.join(os.path.dirname(glb_path), "terminal_voxel_grid.npy")
    np.save(grid_cache, grid)
    log(f"[port-v5] Cached voxel grid -> {grid_cache}")

    ops = grid_to_box_ops(grid)
    log(f"[port-v5] Greedy X+Z box ops: {len(ops):,}")

    # Center terminal cleanly around world origin (0, 0)
    wx_m = sx * VOX_M
    wz_m = sz * VOX_M

    # Scale design ops (0.25m) to runtime voxels (0.125m)
    sub = max(1, int(round(VOX_M / C.VOXEL)))
    ops_arr = np.array(ops, dtype=np.int32)
    ops_arr[:, :6] *= sub

    hm = make_terrain()
    lay = C.MapLayout()
    x0, z0 = -0.5 * sx * VOX_M, -0.5 * sz * VOX_M
    x1, z1 = 0.5 * sx * VOX_M, 0.5 * sz * VOX_M
    top_vy = int(ops_arr[:, 4].max())
    lod = [(0, GROUND_VY * sub, 0, sx * sub, top_vy, sz * sub, int(P["steel_blue"]) if "steel_blue" in P else int(P["concrete_mid_0"]), 5)]

    spec = C.BuildingSpec(
        id=0,
        kind="pier",
        zone=1,
        front="+z",
        x0=x0, z0=z0, x1=x1, z1=z1,
        base_y=SEABED_Y_M,
        found_y=SEABED_Y_M,
        floors=1,
        seed=seed,
        ops=ops_arr,
        lod=lod,
    )
    lay.buildings.append(spec)
    templates = {}

    # Spawn player on clear concrete quay apron looking toward STS cranes & reach stacker
    spawn_z = -wz_m * 0.25
    lay.add_poi("Quay Apron", 0.0, 2.0, spawn_z, 0.0)
    lay.add_poi("STS Cranes", 0.0, 12.0, (quay_lip_vz * VOX_M - wz_m * 0.5), 0.0)

    map_meta = {
        "schema_version": 1,
        "id": "djen_djen_port",
        "display_name": "DEV Container Port Terminal (CC0 Voxel)",
        "description": (
            "DEV-ONLY pure-voxel Container Port Terminal converted directly from "
            "the CC0 1.0 Mint.gg container-port-terminal.glb (19,422 tris). Water slab "
            "stripped cleanly; real ArchGame engine water fills the harbor basin at "
            "sea_level=-1.5m beneath the overhanging STS cranes."
        ),
        "dev_only": True,
        "pure_voxel_terrain": True,
        "spawn_icbm": False,
        "hidden": False,
        "size_meters": 512,
        "difficulty": "Sandbox",
        "generator": "mapgen_cc0_port_terminal 5.0",
        "seed": seed,
        "spawn_pos": [0.0, 2.0, round(spawn_z, 2)],
        "spawn_heading": 0.0,
        "time_of_day": 14.0,
        "weather": "clear",
        "sea_level": SEA_LEVEL_M,
        "has_water": True,
        "desert_sand": False,
        "ambient_audio": "city",
        "preview_image": "preview.ppm",
        "allowed_tools": [
            "explosives", "rocket", "rifle", "wrecking_ball",
            "car_launcher", "hammer", "hose", "extinguisher",
        ],
        "allowed_vehicles": ["humvee", "yukon", "savana"],
    }

    # Delete old map files completely before writing fresh map
    if os.path.isdir(out_dir):
        for fn in os.listdir(out_dir):
            fp = os.path.join(out_dir, fn)
            if os.path.isfile(fp):
                os.remove(fp)

    C.write_map_world(out_dir, map_meta, hm, lay, templates, "mapgen_cc0_port_terminal 5.0", seed, log=log)
    log(f"[port-v5] Wrote pure-voxel map to {out_dir} ({wx_m:.1f}m x {wz_m:.1f}m, {len(ops):,} ops)")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="dev_maps/djen_djen_port")
    ap.add_argument("--glb", default=DEFAULT_GLB)
    ap.add_argument("--seed", type=int, default=2026)
    args = ap.parse_args()
    generate(os.path.abspath(args.out), glb_path=os.path.abspath(args.glb), seed=args.seed)


if __name__ == "__main__":
    main()
