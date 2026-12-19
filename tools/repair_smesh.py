#!/usr/bin/env python3
"""
SINK Voxel SMESH001 Repair & Unification Tool
- Reconstructs a single unified, non-overlapping 3D voxel grid from multi-tier SMESH001 quads
  (eliminates 12.5cm/6.25cm/3.125cm tier overlap & Z-fighting).
- Fills 1-voxel pinholes / Swiss-cheese gaps while keeping 100% crisp Teardown-style voxels.
- Removes isolated salt-and-pepper UV-sampling speckles while preserving markings & decals.
"""
import argparse
import struct
import time
import numpy as np


def read_smesh(path):
    with open(path, "rb") as f:
        magic = f.read(8)
        if magic != b"SMESH001":
            raise ValueError(f"Invalid SMESH magic in {path}: {magic}")
        nparts = struct.unpack("<I", f.read(4))[0]
        parts = []
        for _ in range(nparts):
            nv, ni = struct.unpack("<II", f.read(8))
            arr = np.frombuffer(f.read(nv * 28), dtype=np.float32).reshape(nv, 7).copy() if nv else np.zeros((0, 7), np.float32)
            idx = np.frombuffer(f.read(ni * 4), dtype=np.uint32).copy() if ni else np.zeros((0,), np.uint32)
            parts.append((arr, idx))
        return parts


def write_smesh(path, parts):
    with open(path, "wb") as f:
        f.write(b"SMESH001")
        f.write(struct.pack("<I", len(parts)))
        for verts, indices in parts:
            f.write(struct.pack("<II", len(verts), len(indices)))
            if len(verts):
                buf = bytearray(len(verts) * 28)
                for i, (px, py, pz, nx, ny, nz, col) in enumerate(verts):
                    struct.pack_into("<6fI", buf, i * 28, px, py, pz, nx, ny, nz, col)
                f.write(buf)
            if len(indices):
                f.write(np.asarray(indices, dtype=np.uint32).tobytes())


def extract_quads(arr, idx):
    """Group triangle pairs (or single quads) into axis-aligned rectangles."""
    n_tris = len(idx) // 3
    if n_tris == 0:
        return []
    # In SMESH001 greedy meshing, every quad is 4 consecutive vertices & 6 consecutive indices,
    # or at least 2 consecutive triangles sharing 2 vertices with same normal & color.
    pts = arr[:, :3]
    nrms = arr[:, 3:6]
    cols = arr[:, 6].view(np.uint32)

    t = idx[:n_tris * 3].reshape(n_tris, 3)
    # Process in pairs of triangles (every quad = 2 tris)
    n_quads = n_tris // 2
    t0 = t[0::2][:n_quads]
    t1 = t[1::2][:n_quads]

    quads = []
    for qi in range(n_quads):
        v_ids = np.unique(np.concatenate([t0[qi], t1[qi]]))
        if len(v_ids) != 4:
            # Fallback: rasterize each tri's bbox individually
            for tri in (t0[qi], t1[qi]):
                p = pts[tri]
                n = nrms[tri[0]]
                c = int(cols[tri[0]])
                ax = int(np.argmax(np.abs(n)))
                sgn = 1 if n[ax] >= 0 else -1
                quads.append((ax, sgn, p[:, 0].min(), p[:, 0].max(), p[:, 1].min(), p[:, 1].max(), p[:, 2].min(), p[:, 2].max(), c))
            continue
        p = pts[v_ids]
        n = nrms[v_ids[0]]
        c = int(cols[v_ids[0]])
        ax = int(np.argmax(np.abs(n)))
        sgn = 1 if n[ax] >= 0 else -1
        quads.append((ax, sgn, float(p[:, 0].min()), float(p[:, 0].max()),
                      float(p[:, 1].min()), float(p[:, 1].max()),
                      float(p[:, 2].min()), float(p[:, 2].max()), c))
    return quads


def rasterize_part(arr, idx, vs, fill_holes=True, despeckle=True, mild_grey_smooth=False):
    if len(arr) == 0 or len(idx) == 0:
        return [], []
    pts = arr[:, :3]
    bmin = np.floor(pts.min(axis=0) / vs).astype(np.int32) - 2
    bmax = np.ceil(pts.max(axis=0) / vs).astype(np.int32) + 2
    dims = (bmax - bmin + 1).astype(np.int32)
    nx, ny, nz = int(dims[0]), int(dims[1]), int(dims[2])

    occ = np.zeros((nx, ny, nz), dtype=np.uint8)
    col_grid = np.zeros((nx, ny, nz), dtype=np.uint32)

    quads = extract_quads(arr, idx)
    ox, oy, oz = int(bmin[0]), int(bmin[1]), int(bmin[2])

    for ax, sgn, x0, x1, y0, y1, z0, z1, c in quads:
        ix0 = int(round(x0 / vs)) - ox
        ix1 = int(round(x1 / vs)) - ox
        iy0 = int(round(y0 / vs)) - oy
        iy1 = int(round(y1 / vs)) - oy
        iz0 = int(round(z0 / vs)) - oz
        iz1 = int(round(z1 / vs)) - oz
        if ax == 0:
            ix = ix0 - 1 if sgn > 0 else ix0
            ix = max(0, min(nx - 1, ix))
            y_a, y_b = max(0, iy0), min(ny, max(iy0 + 1, iy1))
            z_a, z_b = max(0, iz0), min(nz, max(iz0 + 1, iz1))
            occ[ix, y_a:y_b, z_a:z_b] = 1
            col_grid[ix, y_a:y_b, z_a:z_b] = c
        elif ax == 1:
            iy = iy0 - 1 if sgn > 0 else iy0
            iy = max(0, min(ny - 1, iy))
            x_a, x_b = max(0, ix0), min(nx, max(ix0 + 1, ix1))
            z_a, z_b = max(0, iz0), min(nz, max(iz0 + 1, iz1))
            occ[x_a:x_b, iy, z_a:z_b] = 1
            col_grid[x_a:x_b, iy, z_a:z_b] = c
        else:
            iz = iz0 - 1 if sgn > 0 else iz0
            iz = max(0, min(nz - 1, iz))
            x_a, x_b = max(0, ix0), min(nx, max(ix0 + 1, ix1))
            y_a, y_b = max(0, iy0), min(ny, max(iy0 + 1, iy1))
            occ[x_a:x_b, y_a:y_b, iz] = 1
            col_grid[x_a:x_b, y_a:y_b, iz] = c

    init_cnt = int(occ.sum())

    if fill_holes:
        # 1) Fill 1-voxel pinholes (empty voxels with >=4 occupied 6-neighbors or opposite-pair enclosed in >=2 axes)
        xp = np.zeros_like(occ); xp[:-1] = occ[1:]
        xm = np.zeros_like(occ); xm[1:]  = occ[:-1]
        yp = np.zeros_like(occ); yp[:, :-1] = occ[:, 1:]
        ym = np.zeros_like(occ); ym[:, 1:]  = occ[:, :-1]
        zp = np.zeros_like(occ); zp[:, :, :-1] = occ[:, :, 1:]
        zm = np.zeros_like(occ); zm[:, :, 1:]  = occ[:, :, :-1]
        n6 = xp + xm + yp + ym + zp + zm
        opp = (xp & xm) + (yp & ym) + (zp & zm)
        holes = (occ == 0) & ((n6 >= 4) | (opp >= 2))
        hx, hy, hz = np.nonzero(holes)
        if len(hx) > 0:
            # Assign color from first occupied neighbor
            for dx, dy, dz in ((1,0,0),(-1,0,0),(0,1,0),(0,-1,0),(0,0,1),(0,0,-1)):
                nx_i = np.clip(hx + dx, 0, nx - 1)
                ny_i = np.clip(hy + dy, 0, ny - 1)
                nz_i = np.clip(hz + dz, 0, nz - 1)
                valid = (occ[nx_i, ny_i, nz_i] == 1) & (col_grid[hx, hy, hz] == 0)
                col_grid[hx[valid], hy[valid], hz[valid]] = col_grid[nx_i[valid], ny_i[valid], nz_i[valid]]
            occ[holes] = 1

    if despeckle:
        # Unpack RGB of occupied voxels
        ox_i, oy_i, oz_i = np.nonzero(occ)
        c_u32 = col_grid[ox_i, oy_i, oz_i]
        r = (c_u32 & 0xFF).astype(np.int16)
        g = ((c_u32 >> 8) & 0xFF).astype(np.int16)
        b = ((c_u32 >> 16) & 0xFF).astype(np.int16)
        a = ((c_u32 >> 24) & 0xFF).astype(np.int16)

        # Gather 6-neighbors + 12 edge-neighbors (18-neighborhood) for fast vectorized median/outlier detection
        nbr_r, nbr_g, nbr_b, nbr_valid = [], [], [], []
        offsets = [
            (1,0,0), (-1,0,0), (0,1,0), (0,-1,0), (0,0,1), (0,0,-1),
            (1,1,0), (1,-1,0), (-1,1,0), (-1,-1,0),
            (1,0,1), (1,0,-1), (-1,0,1), (-1,0,-1),
            (0,1,1), (0,1,-1), (0,-1,1), (0,-1,-1),
        ]
        for dx, dy, dz in offsets:
            x_n = np.clip(ox_i + dx, 0, nx - 1)
            y_n = np.clip(oy_i + dy, 0, ny - 1)
            z_n = np.clip(oz_i + dz, 0, nz - 1)
            inb = (ox_i + dx >= 0) & (ox_i + dx < nx) & (oy_i + dy >= 0) & (oy_i + dy < ny) & (oz_i + dz >= 0) & (oz_i + dz < nz)
            vld = inb & (occ[x_n, y_n, z_n] == 1)
            nc = col_grid[x_n, y_n, z_n]
            nbr_r.append((nc & 0xFF).astype(np.int16))
            nbr_g.append(((nc >> 8) & 0xFF).astype(np.int16))
            nbr_b.append(((nc >> 16) & 0xFF).astype(np.int16))
            nbr_valid.append(vld)

        nr = np.stack(nbr_r, axis=1)      # (N, 18)
        ng = np.stack(nbr_g, axis=1)
        nb = np.stack(nbr_b, axis=1)
        nv = np.stack(nbr_valid, axis=1)

        # Count how many valid neighbors are close in color (within 26 per channel)
        close = nv & (np.abs(nr - r[:, None]) < 26) & (np.abs(ng - g[:, None]) < 26) & (np.abs(nb - b[:, None]) < 26)
        n_close = close.sum(axis=1)
        n_val = nv.sum(axis=1)

        # Compute median of valid neighbors (replace invalid with NaN)
        nr_f = np.where(nv, nr.astype(np.float32), np.nan)
        ng_f = np.where(nv, ng.astype(np.float32), np.nan)
        nb_f = np.where(nv, nb.astype(np.float32), np.nan)
        med_r = np.nanmedian(nr_f, axis=1)
        med_g = np.nanmedian(ng_f, axis=1)
        med_b = np.nanmedian(nb_f, axis=1)
        has_med = (n_val >= 3) & ~np.isnan(med_r)

        med_r_safe = np.nan_to_num(med_r, nan=0.0)
        med_g_safe = np.nan_to_num(med_g, nan=0.0)
        med_b_safe = np.nan_to_num(med_b, nan=0.0)

        # Isolated 1-2 voxel speckles: replace completely with neighbor median
        speckle = has_med & (n_close <= 2)
        r = np.where(speckle, np.round(med_r_safe).astype(np.int16), r)
        g = np.where(speckle, np.round(med_g_safe).astype(np.int16), g)
        b = np.where(speckle, np.round(med_b_safe).astype(np.int16), b)

        if mild_grey_smooth:
            # Clean mottled UV noise on neutral grey fuselage/engine panels while preserving markings/decals
            for _pass in range(2):
                sat = np.maximum(np.maximum(r, g), b) - np.minimum(np.minimum(r, g), b)
                is_grey = has_med & (sat < 26)
                # Also require neighbor median itself to be low-saturation so colored decals stay crisp
                med_sat = np.maximum(np.maximum(med_r_safe, med_g_safe), med_b_safe) - np.minimum(np.minimum(med_r_safe, med_g_safe), med_b_safe)
                is_grey = is_grey & (med_sat < 26)
                diff_med = np.maximum(np.maximum(np.abs(r - med_r_safe), np.abs(g - med_g_safe)), np.abs(b - med_b_safe))
                mottled = is_grey & (diff_med > 5)
                r = np.where(mottled, np.round(0.15 * r + 0.85 * med_r_safe).astype(np.int16), r)
                g = np.where(mottled, np.round(0.15 * g + 0.85 * med_g_safe).astype(np.int16), g)
                b = np.where(mottled, np.round(0.15 * b + 0.85 * med_b_safe).astype(np.int16), b)

        new_c = (a.astype(np.uint32) << 24) | (np.clip(b, 0, 255).astype(np.uint32) << 16) | (np.clip(g, 0, 255).astype(np.uint32) << 8) | np.clip(r, 0, 255).astype(np.uint32)
        col_grid[ox_i, oy_i, oz_i] = new_c

    # Greedy mesh unified non-overlapping grid
    verts = []
    indices = []
    faces = [
        (0,  1, ( 1, 0, 0), 2, 1),
        (0, -1, (-1, 0, 0), 2, 1),
        (1,  1, ( 0, 1, 0), 0, 2),
        (1, -1, ( 0,-1, 0), 0, 2),
        (2,  1, ( 0, 0, 1), 0, 1),
        (2, -1, ( 0, 0,-1), 0, 1),
    ]
    offs = (ox, oy, oz)
    for axis, sign, norm, u_ax, v_ax in faces:
        # Compute exposed face mask in 3D via numpy shift
        exposed = occ.copy()
        if axis == 0:
            if sign > 0: exposed[:-1] &= (occ[1:] == 0)
            else:        exposed[1:]  &= (occ[:-1] == 0)
        elif axis == 1:
            if sign > 0: exposed[:, :-1] &= (occ[:, 1:] == 0)
            else:        exposed[:, 1:]  &= (occ[:, :-1] == 0)
        else:
            if sign > 0: exposed[:, :, :-1] &= (occ[:, :, 1:] == 0)
            else:        exposed[:, :, 1:]  &= (occ[:, :, :-1] == 0)

        ex, ey, ez = np.nonzero(exposed)
        if len(ex) == 0:
            continue
        coords = (ex, ey, ez)
        ecols = col_grid[ex, ey, ez]
        slices = {}
        s_arr = coords[axis]
        u_arr = coords[u_ax]
        v_arr = coords[v_ax]
        for idx_pt in range(len(ex)):
            slices.setdefault(int(s_arr[idx_pt]), {})[(int(u_arr[idx_pt]), int(v_arr[idx_pt]))] = int(ecols[idx_pt])

        for s_val, grid in slices.items():
            us = [p[0] for p in grid]
            vs_ = [p[1] for p in grid]
            u0, u1 = min(us), max(us)
            v0, v1 = min(vs_), max(vs_)
            visited = set()
            p_axis = (s_val + offs[axis] + (1 if sign > 0 else 0)) * vs
            for v in range(v0, v1 + 1):
                for u in range(u0, u1 + 1):
                    if (u, v) in visited or (u, v) not in grid:
                        continue
                    col = grid[(u, v)]
                    w = 1
                    while (u + w, v) not in visited and grid.get((u + w, v)) == col:
                        w += 1
                    h = 1
                    ok = True
                    while ok:
                        for du in range(w):
                            if (u + du, v + h) in visited or grid.get((u + du, v + h)) != col:
                                ok = False
                                break
                        if ok:
                            h += 1
                    for dv in range(h):
                        for du in range(w):
                            visited.add((u + du, v + dv))
                    uu0 = (u + offs[u_ax]) * vs
                    uu1 = (u + w + offs[u_ax]) * vs
                    vv0 = (v + offs[v_ax]) * vs
                    vv1 = (v + h + offs[v_ax]) * vs
                    corners_uv = [(uu0, vv0), (uu1, vv0), (uu1, vv1), (uu0, vv1)]
                    base = len(verts)
                    for cu, cv in corners_uv:
                        pos = [0.0, 0.0, 0.0]
                        pos[axis] = p_axis
                        pos[u_ax] = cu
                        pos[v_ax] = cv
                        verts.append((pos[0], pos[1], pos[2], float(norm[0]), float(norm[1]), float(norm[2]), col))
                    p0 = np.array(verts[base][:3])
                    p1 = np.array(verts[base + 1][:3])
                    p2 = np.array(verts[base + 2][:3])
                    if np.dot(np.cross(p1 - p0, p2 - p0), np.array(norm)) >= 0:
                        indices.extend([base, base + 1, base + 2, base, base + 2, base + 3])
                    else:
                        indices.extend([base, base + 2, base + 1, base, base + 3, base + 2])
    print(f"    rasterized={init_cnt:,} -> final_occ={int(occ.sum()):,} | out verts={len(verts):,}, tris={len(indices)//3:,}")
    return verts, indices


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input")
    ap.add_argument("output")
    ap.add_argument("--body-vs", type=float, default=0.03125)
    ap.add_argument("--glass-vs", type=float, default=0.03125)
    ap.add_argument("--mild-grey-smooth", action="store_true")
    args = ap.parse_args()

    t0 = time.time()
    parts = read_smesh(args.input)
    out_parts = []
    for pi, (arr, idx) in enumerate(parts):
        vs = args.body_vs if pi == 0 else args.glass_vs
        print(f"  Part {pi} (vs={vs}m): in verts={len(arr):,}, tris={len(idx)//3:,}")
        v, i = rasterize_part(arr, idx, vs, fill_holes=True, despeckle=(pi == 0), mild_grey_smooth=(pi == 0 and args.mild_grey_smooth))
        out_parts.append((v, i))
    write_smesh(args.output, out_parts)
    print(f"Saved {args.output} in {time.time() - t0:.1f}s")


if __name__ == "__main__":
    main()
