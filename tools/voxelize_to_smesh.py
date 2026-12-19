#!/usr/bin/env python3
"""
SINK Local Multi-Resolution Voxel Converter (GLB -> SMESH001)
Zero heavy dependencies! Only requires:
    pip install numpy pillow

Quick usage (F-16CM from Sketchfab -> data/aircraft/f16c.smesh):
    python tools/voxelize_to_smesh.py path/to/f16.glb data/aircraft/f16c.smesh --preset f16

If the plane faces backward in-game, just add --flip-z!
"""
import argparse
import io
import json
import math
import os
import struct
import sys
import time

try:
    import numpy as np
except ImportError:
    print("Missing numpy! Run once: pip install numpy pillow")
    sys.exit(1)

try:
    from PIL import Image
    HAS_PIL = True
except ImportError:
    HAS_PIL = False


def pack_rgba(rgb, gloss=0.30):
    r = int(np.clip(round(float(rgb[0]) * 255.0), 0, 255))
    g = int(np.clip(round(float(rgb[1]) * 255.0), 0, 255))
    b = int(np.clip(round(float(rgb[2]) * 255.0), 0, 255))
    a = int(np.clip(round(float(gloss) * 255.0), 0, 255))
    return (a << 24) | (b << 16) | (g << 8) | r


# ---------------------------------------------------------------------------
# Pure-Python GLB 2.0 Parser (supports node hierarchies, TRS/matrix, UVs, PBR textures)
# ---------------------------------------------------------------------------
COMP_DTYPE = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
TYPE_CNT   = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def quat_to_mat4(q):
    x, y, z, w = q
    m = np.eye(4, dtype=np.float64)
    m[0, 0] = 1 - 2*(y*y + z*z); m[0, 1] = 2*(x*y - z*w);     m[0, 2] = 2*(x*z + y*w)
    m[1, 0] = 2*(x*y + z*w);     m[1, 1] = 1 - 2*(x*x + z*z); m[1, 2] = 2*(y*z - x*w)
    m[2, 0] = 2*(x*z - y*w);     m[2, 1] = 2*(y*z + x*w);     m[2, 2] = 1 - 2*(x*x + y*y)
    return m


def node_matrix(node):
    if "matrix" in node:
        return np.array(node["matrix"], dtype=np.float64).reshape(4, 4).T
    m = np.eye(4, dtype=np.float64)
    if "translation" in node:
        m[:3, 3] = node["translation"]
    if "rotation" in node:
        m = m @ quat_to_mat4(node["rotation"])
    if "scale" in node:
        s = np.eye(4, dtype=np.float64)
        s[0, 0], s[1, 1], s[2, 2] = node["scale"]
        m = m @ s
    return m


def read_accessor(gltf, bin_data, acc_idx):
    acc = gltf["accessors"][acc_idx]
    bv = gltf["bufferViews"][acc["bufferView"]]
    dt = COMP_DTYPE[acc["componentType"]]
    cnt = TYPE_CNT[acc["type"]]
    n = acc["count"]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    stride = bv.get("byteStride", np.dtype(dt).itemsize * cnt)
    elem_sz = np.dtype(dt).itemsize * cnt
    if stride == elem_sz:
        arr = np.frombuffer(bin_data, dtype=dt, count=n * cnt, offset=off).reshape(n, cnt)
    else:
        raw = np.frombuffer(bin_data, dtype=np.uint8, count=n * stride, offset=off).reshape(n, stride)
        arr = np.frombuffer(raw[:, :elem_sz].copy(), dtype=dt).reshape(n, cnt)
    return arr.astype(np.float32) if dt == np.float32 else arr


def load_glb(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, version, length = struct.unpack_from("<4sII", data, 0)
    if magic != b"glTF":
        raise ValueError("Only binary .glb files are supported directly. In Blender/Sketchfab download as .glb!")
    pos = 12
    gltf = None
    bin_data = b""
    while pos < len(data):
        clen, ctype = struct.unpack_from("<I4s", data, pos)
        pos += 8
        chunk = data[pos:pos + clen]
        pos += clen
        if ctype == b"JSON":
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == b"BIN\x00":
            bin_data = chunk

    # Decode embedded images if Pillow is available
    images = {}
    if HAS_PIL and "images" in gltf:
        for i, img_def in enumerate(gltf["images"]):
            if "bufferView" in img_def:
                bv = gltf["bufferViews"][img_def["bufferView"]]
                off = bv.get("byteOffset", 0)
                raw = bin_data[off:off + bv["byteLength"]]
                try:
                    im = Image.open(io.BytesIO(raw)).convert("RGBA")
                    images[i] = np.asarray(im, dtype=np.float32) / 255.0
                except Exception:
                    pass

    materials = gltf.get("materials", [])
    textures = gltf.get("textures", [])
    nodes = gltf.get("nodes", [])
    meshes_def = gltf.get("meshes", [])

    # Traverse scene graph to collect (verts, faces, face_rgb, is_glass)
    out_prims = []

    def visit(node_idx, parent_m):
        nd = nodes[node_idx]
        cur_m = parent_m @ node_matrix(nd)
        if "mesh" in nd:
            mdef = meshes_def[nd["mesh"]]
            for prim in mdef.get("primitives", []):
                if prim.get("mode", 4) != 4:
                    continue
                attrs = prim.get("attributes", {})
                if "POSITION" not in attrs:
                    continue
                v = read_accessor(gltf, bin_data, attrs["POSITION"]).astype(np.float64)
                # Transform vertices
                vh = np.hstack([v, np.ones((len(v), 1), dtype=np.float64)])
                vt = (vh @ cur_m.T)[:, :3].astype(np.float32)
                if "indices" in prim:
                    idx = read_accessor(gltf, bin_data, prim["indices"]).reshape(-1).astype(np.int32)
                else:
                    idx = np.arange(len(vt), dtype=np.int32)
                n_tri = len(idx) // 3
                if n_tri == 0:
                    continue
                faces = idx[:n_tri * 3].reshape(n_tri, 3)

                # Material & texture color per face
                rgb = np.full((n_tri, 3), [0.54, 0.57, 0.60], dtype=np.float32)
                is_glass = False
                mi = prim.get("material")
                if mi is not None and mi < len(materials):
                    mat = materials[mi]
                    mname = (mat.get("name") or "").lower()
                    if any(k in mname for k in ("glass", "canopy", "window", "windshield", "transp")):
                        is_glass = True
                    if mat.get("alphaMode") == "BLEND":
                        is_glass = True
                    pbr = mat.get("pbrMetallicRoughness", {})
                    bcf = pbr.get("baseColorFactor")
                    if bcf and len(bcf) >= 4:
                        rgb[:] = np.clip(bcf[:3], 0.0, 1.0)
                        if bcf[3] < 0.82:
                            is_glass = True
                    bct = pbr.get("baseColorTexture")
                    if bct is not None and "TEXCOORD_0" in attrs:
                        ti = bct.get("index", 0)
                        if ti < len(textures):
                            src = textures[ti].get("source")
                            if src in images:
                                arr = images[src]
                                h, w, _ = arr.shape
                                uvs = read_accessor(gltf, bin_data, attrs["TEXCOORD_0"]).astype(np.float32)
                                fuv = uvs[faces].mean(axis=1)
                                u = np.mod(fuv[:, 0], 1.0)
                                vv = np.mod(fuv[:, 1], 1.0)
                                px = np.clip((u * (w - 1)).astype(np.int32), 0, w - 1)
                                py = np.clip((vv * (h - 1)).astype(np.int32), 0, h - 1)
                                samp = arr[py, px]
                                rgb = samp[:, :3] * rgb
                                if samp[:, 3].mean() < 0.80:
                                    is_glass = True
                out_prims.append((vt, faces, rgb, is_glass))
        for ch in nd.get("children", []):
            visit(ch, cur_m)

    scene_idx = gltf.get("scene", 0)
    scenes = gltf.get("scenes", [])
    roots = scenes[scene_idx].get("nodes", []) if scenes else list(range(len(nodes)))
    for r in roots:
        visit(r, np.eye(4, dtype=np.float64))
    return out_prims


def sample_surface(verts, faces, n_samples, rng):
    v0 = verts[faces[:, 0]]
    v1 = verts[faces[:, 1]]
    v2 = verts[faces[:, 2]]
    areas = 0.5 * np.linalg.norm(np.cross(v1 - v0, v2 - v0), axis=1)
    tot = areas.sum()
    if tot <= 1e-12:
        return np.empty((0, 3), dtype=np.float32), np.empty((0,), dtype=np.int32)
    cdf = np.cumsum(areas) / tot
    r = rng.random(n_samples)
    f_idx = np.searchsorted(cdf, r)
    f_idx = np.clip(f_idx, 0, len(faces) - 1)
    r1 = np.sqrt(rng.random(n_samples)).astype(np.float32)[:, None]
    r2 = rng.random(n_samples).astype(np.float32)[:, None]
    pts = (1.0 - r1) * v0[f_idx] + (r1 * (1.0 - r2)) * v1[f_idx] + (r1 * r2) * v2[f_idx]
    return pts, f_idx


def greedy_mesh_tier(vox_dict, vs):
    if not vox_dict:
        return [], []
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
    for axis, sign, norm, u_ax, v_ax in faces:
        slices = {}
        for k, col in vox_dict.items():
            nb = list(k)
            nb[axis] += sign
            if tuple(nb) in vox_dict:
                continue
            slices.setdefault(k[axis], {})[(k[u_ax], k[v_ax])] = col
        for s, grid in slices.items():
            us = [p[0] for p in grid]
            vs_ = [p[1] for p in grid]
            u0, u1 = min(us), max(us)
            v0, v1 = min(vs_), max(vs_)
            visited = set()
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
                    p_axis = (s + (1 if sign > 0 else 0)) * vs
                    corners_uv = [
                        (u * vs,       v * vs),
                        ((u + w) * vs, v * vs),
                        ((u + w) * vs, (v + h) * vs),
                        (u * vs,       (v + h) * vs),
                    ]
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
    return verts, indices


def write_smesh(path, parts):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, "wb") as f:
        f.write(b"SMESH001")
        f.write(struct.pack("<I", len(parts)))
        for verts, indices in parts:
            f.write(struct.pack("<II", len(verts), len(indices)))
            if verts:
                buf = bytearray(len(verts) * 28)
                for idx, (px, py, pz, nx, ny, nz, col) in enumerate(verts):
                    struct.pack_into("<6fI", buf, idx * 28, px, py, pz, nx, ny, nz, col)
                f.write(buf)
            if indices:
                f.write(np.asarray(indices, dtype=np.uint32).tobytes())


def classify_tier_aircraft(pts, bmin, bmax, is_glass):
    if is_glass:
        return np.full(len(pts), 2, dtype=np.int8)
    span = bmax - bmin
    z_norm = (pts[:, 2] - bmin[2]) / max(1e-4, span[2])
    x_abs = np.abs(pts[:, 0])
    y_rel = (pts[:, 1] - bmin[1]) / max(1e-4, span[1])

    tiers = np.zeros(len(pts), dtype=np.int8)  # 12.5 cm main core
    med = (x_abs > span[0] * 0.14) | (z_norm < 0.22) | (z_norm > 0.78) | (y_rel > 0.55)
    tiers[med] = 1  # 6.25 cm wings, tail, intake
    fine = (
        (z_norm > 0.88) |
        (z_norm < 0.08) |
        (x_abs > span[0] * 0.42) |
        ((x_abs > span[0] * 0.12) & (pts[:, 1] < (bmin[1] + span[1] * 0.28)))
    )
    tiers[fine] = 2  # 3.125 cm canopy, nose pitot, JSOW missiles, wingtips, nozzle
    return tiers


def main():
    ap = argparse.ArgumentParser(description="Convert .glb to SINK multi-res voxel SMESH001 (12.5 / 6.25 / 3.125 cm)")
    ap.add_argument("input", help="Input .glb file")
    ap.add_argument("output", help="Output .smesh file (e.g. data/aircraft/f16c.smesh)")
    ap.add_argument("--preset", choices=["f16", "aircraft", "vehicle"], default="f16")
    ap.add_argument("--length", type=float, default=0.0, help="Target length in metres (default: 14.95 for f16)")
    ap.add_argument("--flip-z", action="store_true", help="Rotate 180 deg around Y if nose faces backward")
    ap.add_argument("--rot-y", type=float, default=0.0, help="Extra Y rotation in degrees")
    ap.add_argument("--samples", type=int, default=550000, help="Surface sample points (default 550,000)")
    args = ap.parse_args()

    t0 = time.time()
    print(f"[1/4] Loading GLB: {args.input} (Pillow textures: {'ON' if HAS_PIL else 'OFF'}) ...")
    prims = load_glb(args.input)
    if not prims:
        print("ERROR: No valid triangles found in GLB!")
        sys.exit(1)

    all_v = np.vstack([p[0] for p in prims])
    bmin, bmax = all_v.min(axis=0), all_v.max(axis=0)
    ext = bmax - bmin
    print(f"      Raw bounds: X={ext[0]:.2f}, Y={ext[1]:.2f}, Z={ext[2]:.2f} ({len(prims)} primitives)")

    # Auto-align longest horizontal axis to Z
    ang_deg = args.rot_y
    if ext[0] > ext[2] * 1.15:
        ang_deg += 90.0
        print("      Auto-rotated +90 deg around Y so length aligns with Z")
    if args.flip_z:
        ang_deg += 180.0
    if abs(ang_deg) > 1e-3:
        rad = math.radians(ang_deg)
        c, s = math.cos(rad), math.sin(rad)
        R = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]], dtype=np.float32)
        prims = [(v @ R.T, f, rgb, g) for (v, f, rgb, g) in prims]

    all_v = np.vstack([p[0] for p in prims])
    bmin, bmax = all_v.min(axis=0), all_v.max(axis=0)
    ext = bmax - bmin

    target_len = args.length if args.length > 0 else (14.95 if args.preset == "f16" else (15.0 if args.preset == "aircraft" else 5.0))
    scale = target_len / max(1e-5, float(ext[2]))
    center = (bmin + bmax) * 0.5
    if args.preset == "vehicle":
        offset = np.array([-center[0], -bmin[1], -center[2]], dtype=np.float32)
    else:
        offset = np.array([-center[0], -(bmin[1] + ext[1] * 0.22), -center[2]], dtype=np.float32)

    prims = [((v + offset) * scale, f, rgb, g) for (v, f, rgb, g) in prims]
    all_v = np.vstack([p[0] for p in prims])
    bmin, bmax = all_v.min(axis=0), all_v.max(axis=0)
    print(f"      Scaled to: X={bmax[0]-bmin[0]:.2f}m, Y={bmax[1]-bmin[1]:.2f}m, Z={bmax[2]-bmin[2]:.2f}m")

    print(f"[2/4] Sampling {args.samples:,} points into 3-tier voxels (12.5 / 6.25 / 3.125 cm) ...")
    prim_areas = []
    for v, f, _, _ in prims:
        a = 0.5 * np.linalg.norm(np.cross(v[f[:, 1]] - v[f[:, 0]], v[f[:, 2]] - v[f[:, 0]]), axis=1).sum()
        prim_areas.append(max(1e-6, float(a)))
    tot_area = sum(prim_areas)

    rng = np.random.default_rng(42)
    tier_sizes = [0.125, 0.0625, 0.03125]
    body_tiers = [{}, {}, {}]
    glass_tiers = [{}, {}, {}]

    for (v, f, face_rgb, is_glass), area in zip(prims, prim_areas):
        n_pts = max(400, int(args.samples * (area / tot_area)))
        pts, f_idx = sample_surface(v, f, n_pts, rng)
        if len(pts) == 0:
            continue
        cols = np.clip(np.round(face_rgb[f_idx] * 31.0), 0, 31) / 31.0
        tiers = classify_tier_aircraft(pts, bmin, bmax, is_glass) if args.preset != "vehicle" else np.full(len(pts), 2 if is_glass else 1, dtype=np.int8)
        target = glass_tiers if is_glass else body_tiers
        gloss = 0.90 if is_glass else 0.45

        for ti, vs in enumerate(tier_sizes):
            mask = (tiers == ti)
            if not np.any(mask):
                continue
            p_sub = pts[mask]
            c_sub = cols[mask]
            ijk = np.floor(p_sub / vs).astype(np.int32)
            _, uniq_idx = np.unique(ijk, axis=0, return_index=True)
            d = target[ti]
            for idx in uniq_idx:
                key = (int(ijk[idx, 0]), int(ijk[idx, 1]), int(ijk[idx, 2]))
                if key not in d:
                    d[key] = pack_rgba(c_sub[idx], gloss)

    tot_body = sum(len(d) for d in body_tiers)
    tot_glass = sum(len(d) for d in glass_tiers)
    print(f"      Voxels: body={tot_body:,} (12.5cm:{len(body_tiers[0]):,}, 6.25cm:{len(body_tiers[1]):,}, 3.125cm:{len(body_tiers[2]):,}) | glass={tot_glass:,}")

    print("[3/4] Greedy-meshing all voxel tiers ...")
    body_v, body_i = [], []
    for ti, vs in enumerate(tier_sizes):
        v, idx = greedy_mesh_tier(body_tiers[ti], vs)
        off = len(body_v)
        body_v.extend(v)
        body_i.extend([i + off for i in idx])

    glass_v, glass_i = [], []
    for ti, vs in enumerate(tier_sizes):
        v, idx = greedy_mesh_tier(glass_tiers[ti], vs)
        off = len(glass_v)
        glass_v.extend(v)
        glass_i.extend([i + off for i in idx])

    parts = [(body_v, body_i)]
    if glass_v:
        parts.append((glass_v, glass_i))

    print(f"[4/4] Writing {args.output} ...")
    write_smesh(args.output, parts)
    sz_mb = os.path.getsize(args.output) / (1024 * 1024)
    print(f"DONE in {time.time() - t0:.1f}s! -> {args.output} ({len(body_i)//3:,} body tris, {len(glass_i)//3:,} glass tris, {sz_mb:.2f} MB)")


if __name__ == "__main__":
    main()
