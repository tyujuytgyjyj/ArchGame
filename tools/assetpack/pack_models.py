#!/usr/bin/env python3
"""
ArchGame Phase 6 Asset Pipeline (tools/assetpack/pack_models.py)
- Scans raw GLB files, skipping trees/palms AND map buildings/structures.
- Tolerantly matches filenames against manifest.json (unknown files -> prop_<n>).
- Generates 3-level LODs, baked linear vertex colors from downscaled PBR textures,
  compound-box collision proxies, named part metadata, and animation/skeleton detection.
- Strips all original filenames/node/material/author strings and writes obfuscated,
  zlib-compressed, CRC32-checked data/models.pak + private build_reports/id_map.txt
  + CREDITS.txt + build_reports/assetpack_report.txt.
"""
import argparse, hashlib, io, json, math, os, struct, sys, zlib
from pathlib import Path
import numpy as np

try:
    from PIL import Image
    HAS_PIL = True
except ImportError:
    HAS_PIL = False

PAK_MAGIC = b"AGMP0001"
PAK_VERSION = 3
PAK_SALT = b"ArchGamePhase6_OpaqueSalt_2026"
OBF_KEY = hashlib.sha256(b"ArchGamePhase6_LightObfuscationKey_v1").digest()

PART_PATTERNS = [
    (1, "wheel",     ["wheel", "tire", "tyre"]),
    (2, "steer",     ["steer", "wheel_fl", "wheel_fr", "front_wheel"]),
    (3, "turret",    ["turret", "launcher", "pod", "rack"]),
    (4, "rotor",     ["rotor", "prop", "blade", "fan"]),
    (5, "gear",      ["gear", "strut", "landing"]),
    (6, "bomb_bay",  ["bomb_bay", "bay_door", "bombbay"]),
    (7, "muzzle",    ["muzzle", "barrel", "launch", "tube"]),
    (8, "exhaust",   ["exhaust", "nozzle", "tailpipe"]),
    (9, "light",     ["light", "lamp", "beacon", "headlight"]),
    (10, "grip",     ["grip", "handle", "hand"]),
]

def fnv1a_64(text: str) -> int:
    h = 0xcbf29ce484222325
    for b in text.encode("utf-8"):
        h ^= b
        h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
    return h

def opaque_id(text: str) -> int:
    d = hashlib.sha256(PAK_SALT + text.encode("utf-8")).digest()
    return struct.unpack("<Q", d[:8])[0]

def xor_obfuscate(data: bytes, asset_hash: int) -> bytes:
    mask64 = 0xFFFFFFFFFFFFFFFF
    st = (asset_hash ^ 0xA6C49E217F5B3D19) & mask64
    out = bytearray(data)
    n = len(out)
    i = 0
    while i < n:
        st = (st + 0x9E3779B97F4A7C15) & mask64
        z = st
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & mask64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & mask64
        z = (z ^ (z >> 31)) & mask64
        kb = struct.pack("<Q", z)
        rem = min(8, n - i)
        for k in range(rem):
            out[i + k] ^= kb[k]
        i += rem
    return bytes(out)

def is_glass_mat(mat: dict, node_name: str = "", mesh_name: str = "") -> bool:
    mname = (mat.get("name", "") or "").lower()
    nn = (node_name or "").lower()
    mn = (mesh_name or "").lower()
    keys = ("glass", "window", "windshield", "windscreen", "canopy", "vitre",
            "glazing", "steklo", "okno", "cockpit_glass", "transp")
    if any(k in mname for k in keys) or any(k in nn for k in keys) or any(k in mn for k in keys):
        return True
    if mat.get("alphaMode") == "BLEND":
        return True
    exts = mat.get("extensions", {})
    if "KHR_materials_transmission" in exts:
        if float(exts["KHR_materials_transmission"].get("transmissionFactor", 1.0)) > 0.1:
            return True
    pbr = mat.get("pbrMetallicRoughness", {})
    sg = exts.get("KHR_materials_pbrSpecularGlossiness", {})
    bcf = pbr.get("baseColorFactor") or sg.get("diffuseFactor")
    if bcf and len(bcf) >= 4 and float(bcf[3]) < 0.78:
        return True
    return False

def pack_rgba(r, g, b, a) -> int:
    rb = int(np.clip(round(float(r) * 255.0), 0, 255))
    gb = int(np.clip(round(float(g) * 255.0), 0, 255))
    bb = int(np.clip(round(float(b) * 255.0), 0, 255))
    ab = int(np.clip(round(float(a) * 255.0), 0, 255))
    return rb | (gb << 8) | (bb << 16) | (ab << 24)

def node_mat(n):
    if "matrix" in n:
        return np.array(n["matrix"], dtype=np.float64).reshape(4, 4).T
    M = np.eye(4)
    if "translation" in n:
        T = np.eye(4); T[:3, 3] = n["translation"]; M = M @ T
    if "rotation" in n:
        x, y, z, w = n["rotation"]
        R = np.array([
            [1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w), 0],
            [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w), 0],
            [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y), 0],
            [0,0,0,1]
        ], dtype=np.float64)
        M = M @ R
    if "scale" in n:
        s = n["scale"]; M = M @ np.diag([s[0], s[1], s[2], 1.0])
    return M

def decimate_lod(verts_arr, idx_arr, ratio: float):
    """Fast spatial vertex-clustering LOD simplifier (preserves silhouette & colors)."""
    if len(idx_arr) < 120 or ratio >= 0.99:
        return verts_arr, idx_arr
    pts = verts_arr[:, :3]
    mn, mx = pts.min(axis=0), pts.max(axis=0)
    ext = np.maximum(mx - mn, 1e-4)
    # Target grid resolution proportional to sqrt(ratio * verts)
    target_v = max(24, int(len(verts_arr) * ratio))
    cell_n = max(4.0, min(96.0, (target_v ** (1.0 / 3.0)) * 2.2))
    cell_sz = float(ext.max()) / cell_n
    q = np.floor((pts - mn) / max(cell_sz, 1e-5)).astype(np.int64)
    # Unique cell keys
    keys = (q[:, 0] + 100000) * 10000000000 + (q[:, 1] + 100000) * 100000 + (q[:, 2] + 100000)
    _, inv, counts = np.unique(keys, return_inverse=True, return_counts=True)
    n_new = len(counts)
    new_v = np.zeros((n_new, 7), dtype=np.float32)
    for col in range(6):
        np.add.at(new_v[:, col], inv, verts_arr[:, col])
        new_v[:, col] /= counts
    # Normalize normals
    nl = np.linalg.norm(new_v[:, 3:6], axis=1, keepdims=True)
    new_v[:, 3:6] = np.where(nl > 1e-6, new_v[:, 3:6] / np.maximum(nl, 1e-6), np.array([0, 1, 0], dtype=np.float32))
    # Pick representative color per cell (first vertex in cell)
    first_idx = np.zeros(n_new, dtype=np.int64)
    first_idx[inv] = np.arange(len(inv))
    new_v[:, 6] = verts_arr[first_idx, 6]

    tris = inv[idx_arr].reshape(-1, 3)
    valid = (tris[:, 0] != tris[:, 1]) & (tris[:, 1] != tris[:, 2]) & (tris[:, 0] != tris[:, 2])
    new_idx = tris[valid].astype(np.uint32).reshape(-1)
    if len(new_idx) < 3:
        return verts_arr, idx_arr
    return new_v, new_idx

def process_glb(glb_path: Path, cfg: dict, tex_cap: int):
    raw = glb_path.read_bytes()
    if len(raw) < 20:
        raise ValueError("File too small to be GLB")
    magic, ver, _ = struct.unpack_from("<III", raw, 0)
    if magic != 0x46546C67 or ver != 2:
        raise ValueError("Not a GLB 2.0 file")
    c0_len, _ = struct.unpack_from("<II", raw, 12)
    gltf = json.loads(raw[20:20+c0_len].decode("utf-8"))
    c1_off = 20 + c0_len
    bin_data = b""
    if c1_off + 8 <= len(raw):
        c1_len, _ = struct.unpack_from("<II", raw, c1_off)
        bin_data = raw[c1_off+8:c1_off+8+c1_len]

    warnings = []
    tex_sizes = []
    images = []
    for img_def in gltf.get("images", []):
        if "bufferView" not in img_def:
            images.append(None); warnings.append("external_or_missing_image"); continue
        bv = gltf["bufferViews"][img_def["bufferView"]]
        off = bv.get("byteOffset", 0)
        img_bytes = bin_data[off:off+bv["byteLength"]]
        if HAS_PIL:
            try:
                im = Image.open(io.BytesIO(img_bytes)).convert("RGBA")
                w, h = im.size
                tex_sizes.append(f"{w}x{h}")
                if max(w, h) > tex_cap:
                    sc = tex_cap / float(max(w, h))
                    im = im.resize((max(1, int(w*sc)), max(1, int(h*sc))), Image.Resampling.LANCZOS)
                images.append(np.asarray(im, dtype=np.float32) / 255.0)
            except Exception:
                images.append(None); warnings.append("corrupt_texture")
        else:
            images.append(None)

    def get_acc(idx):
        acc = gltf["accessors"][idx]
        bv = gltf["bufferViews"][acc["bufferView"]]
        off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
        cmap = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
        tcnt = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}
        dt = np.dtype(cmap[acc["componentType"]])
        nc = tcnt[acc["type"]]
        cnt = acc["count"]
        stride = bv.get("byteStride", dt.itemsize * nc)
        if stride == dt.itemsize * nc:
            arr = np.frombuffer(bin_data, dtype=dt, count=cnt*nc, offset=off)
            return arr.reshape(cnt, nc) if nc > 1 else arr
        out = np.zeros((cnt, nc), dtype=dt)
        for k in range(cnt):
            out[k] = np.frombuffer(bin_data, dtype=dt, count=nc, offset=off + k*stride)
        return out[:, 0] if nc == 1 else out

    nodes = gltf.get("nodes", [])
    world_mats = [np.eye(4)] * len(nodes)
    def walk(ni, pm):
        world_mats[ni] = pm @ node_mat(nodes[ni])
        for ch in nodes[ni].get("children", []): walk(ch, world_mats[ni])
    scenes = gltf.get("scenes", [])
    if scenes:
        for r in scenes[gltf.get("scene", 0)].get("nodes", []): walk(r, np.eye(4))

    # First pass: collect raw world bounds & detect parts
    raw_min = np.array([1e9, 1e9, 1e9])
    raw_max = np.array([-1e9, -1e9, -1e9])
    part_nodes = []
    for ni, n in enumerate(nodes):
        if "mesh" not in n: continue
        M = world_mats[ni]
        mesh = gltf["meshes"][n["mesh"]]
        nmin = np.array([1e9, 1e9, 1e9]); nmax = np.array([-1e9, -1e9, -1e9])
        for prim in mesh.get("primitives", []):
            if "POSITION" not in prim.get("attributes", {}): continue
            pos = get_acc(prim["attributes"]["POSITION"]).astype(np.float64)
            pw = (np.hstack([pos, np.ones((len(pos), 1))]) @ M.T)[:, :3]
            nmin = np.minimum(nmin, pw.min(axis=0))
            nmax = np.maximum(nmax, pw.max(axis=0))
        if nmin[0] < 1e8:
            raw_min = np.minimum(raw_min, nmin)
            raw_max = np.maximum(raw_max, nmax)
            part_nodes.append((ni, n.get("name", f"node_{ni}"), nmin, nmax))

    if raw_min[0] > 1e8:
        raise ValueError("GLB contains no valid mesh geometry")

    raw_ext = raw_max - raw_min
    if raw_ext.max() > 500.0:
        warnings.append(f"huge_raw_scale({raw_ext.max():.1f}m)_auto_normalized")

    # Compute normalization matrix -> ArchGame body frame (+X left, +Y up, +Z nose/forward)
    target_sz = float(cfg.get("target_size", 0.0))
    size_axis = cfg.get("size_axis", "max")
    if size_axis == "x": ref_d = raw_ext[0]
    elif size_axis == "y": ref_d = raw_ext[1]
    elif size_axis == "z": ref_d = raw_ext[2]
    else: ref_d = float(raw_ext.max())
    sc = (target_sz / max(ref_d, 1e-4)) if target_sz > 0.0 else 1.0

    cen = 0.5 * (raw_min + raw_max)
    if cfg.get("ground_pivot", False):
        cen[1] = raw_min[1] - float(cfg.get("y_offset", 0.0)) / max(sc, 1e-6)

    fwd = cfg.get("forward", "+z").lower()
    R = np.eye(4)
    if fwd == "-z":
        R[0, 0] = -1.0; R[2, 2] = -1.0  # 180 deg around Y
    elif fwd == "+x":
        R[0, 0] = 0; R[0, 2] = -1; R[2, 0] = 1; R[2, 2] = 0
    elif fwd == "-x":
        R[0, 0] = 0; R[0, 2] = 1; R[2, 0] = -1; R[2, 2] = 0
    # Literal ArchGame_Ultra.cpp L5577: if a vehicle GLB is oriented sideways (length along X > 1.15 * Z),
    # rotate 90 deg around Y so the vehicle nose faces -Z and wheels sit on +/-X!
    if cfg.get("category") == "vehicle" and raw_ext[0] > raw_ext[2] * 1.15 and fwd in ("-z", "+z"):
        R_fix = np.eye(4)
        R_fix[0, 0] = 0.0; R_fix[0, 2] = 1.0
        R_fix[2, 0] = -1.0; R_fix[2, 2] = 0.0
        R = R @ R_fix

    T_off = np.eye(4)
    if "offset" in cfg:
        T_off[:3, 3] = cfg["offset"]
    T_cen = np.eye(4); T_cen[:3, 3] = -cen
    S_mat = np.diag([sc, sc, sc, 1.0])
    T_norm = T_off @ R @ S_mat @ T_cen

    # Second pass: extract geometry into opaque body + translucent glass
    parts_geom = {"body": ([], []), "glass": ([], [])}
    proxy_boxes = []
    detected_parts = []
    overrides = cfg.get("part_overrides", {})

    for ni, nname, nmin, nmax in part_nodes:
        # Transform part bounds for collision proxy & part metadata
        corners = np.array([[x, y, z, 1.0] for x in (nmin[0], nmax[0]) for y in (nmin[1], nmax[1]) for z in (nmin[2], nmax[2])])
        tc = (corners @ T_norm.T)[:, :3]
        pmin, pmax = tc.min(axis=0), tc.max(axis=0)
        pcen = 0.5 * (pmin + pmax)
        phalf = 0.5 * (pmax - pmin)

        # Auto-detect semantic part role (or override)
        low = nname.lower()
        ptag = 0; pname_role = ""
        if nname in overrides:
            pname_role = overrides[nname]
            for tid, tname, _ in PART_PATTERNS:
                if tname == pname_role: ptag = tid; break
        else:
            for tid, tname, keys in PART_PATTERNS:
                if any(k in low for k in keys):
                    ptag = tid; pname_role = tname; break
        if ptag > 0:
            detected_parts.append((ptag, pname_role, nname, pcen.tolist(), phalf.tolist()))
        if len(proxy_boxes) < 6 and np.all(phalf > 0.02):
            proxy_boxes.append((pmin.tolist(), pmax.tolist()))

        M = T_norm @ world_mats[ni]
        M3 = M[:3, :3]
        Nmat = np.linalg.inv(M3).T
        det = np.linalg.det(M3)
        mesh = gltf["meshes"][nodes[ni]["mesh"]]
        for prim in mesh.get("primitives", []):
            if prim.get("mode", 4) != 4 or "POSITION" not in prim.get("attributes", {}): continue
            pos = get_acc(prim["attributes"]["POSITION"]).astype(np.float64)
            nv = len(pos)
            pw = (np.hstack([pos, np.ones((nv, 1))]) @ M.T)[:, :3]
            if "NORMAL" in prim["attributes"]:
                nrm = get_acc(prim["attributes"]["NORMAL"]).astype(np.float64)
                nw = nrm @ Nmat.T
                nl = np.linalg.norm(nw, axis=1, keepdims=True)
                nw = np.where(nl > 1e-8, nw / np.maximum(nl, 1e-8), np.array([0.0, 1.0, 0.0]))
            else:
                nw = np.tile(np.array([[0.0, 1.0, 0.0]]), (nv, 1))
            uv = get_acc(prim["attributes"]["TEXCOORD_0"]).astype(np.float64) if "TEXCOORD_0" in prim["attributes"] else None
            idx = get_acc(prim["indices"]).astype(np.uint32) if "indices" in prim else np.arange(nv, dtype=np.uint32)
            if det < 0:
                idx = idx.reshape(-1, 3)[:, [0, 2, 1]].reshape(-1)

            mat_i = prim.get("material", -1)
            mat = gltf["materials"][mat_i] if mat_i >= 0 else {}
            mname = mat.get("name", "")
            pbr = mat.get("pbrMetallicRoughness", {})
            sg = mat.get("extensions", {}).get("KHR_materials_pbrSpecularGlossiness", {})
            bcf = pbr.get("baseColorFactor") or sg.get("diffuseFactor") or [0.75, 0.75, 0.75, 1.0]
            if len(bcf) == 3: bcf = list(bcf) + [1.0]
            is_glass = is_glass_mat(mat, nname, mesh.get("name", ""))
            gloss = 0.96 if is_glass else 0.35

            tex_img = None
            tex_ref = pbr.get("baseColorTexture") or sg.get("diffuseTexture")
            if tex_ref is not None and uv is not None and "textures" in gltf:
                ti = gltf["textures"][tex_ref["index"]].get("source", -1)
                if 0 <= ti < len(images) and images[ti] is not None:
                    tex_img = images[ti]

            colors = np.zeros(nv, dtype=np.uint32)
            if is_glass:
                # Lift dark/black GLB glass materials to clear sky-tinted automotive/aircraft glass
                gr = max(float(bcf[0]), 0.48)
                gg = max(float(bcf[1]), 0.62)
                gb = max(float(bcf[2]), 0.74)
                colors[:] = pack_rgba(gr, gg, gb, gloss)
            elif tex_img is not None:
                H, W, _ = tex_img.shape
                u = np.mod(uv[:, 0], 1.0); v = np.mod(uv[:, 1], 1.0)
                px = np.clip((u * (W - 1)).astype(np.int32), 0, W - 1)
                py = np.clip((v * (H - 1)).astype(np.int32), 0, H - 1)
                lin = np.power(np.clip(tex_img[py, px, :3], 0.0, 1.0), 2.2) * np.array(bcf[:3], dtype=np.float32)
                for k in range(nv):
                    colors[k] = pack_rgba(lin[k, 0], lin[k, 1], lin[k, 2], gloss)
            else:
                colors[:] = pack_rgba(bcf[0], bcf[1], bcf[2], gloss)

            key = "glass" if is_glass else "body"
            vlist, ilist = parts_geom[key]
            base = len(vlist)
            # Store color as float32 bit-cast only in numpy array later; keep tuple for clean packing
            for k in range(nv):
                vlist.append((pw[k, 0], pw[k, 1], pw[k, 2], nw[k, 0], nw[k, 1], nw[k, 2], int(colors[k])))
            ilist.extend((idx + base).tolist())

    def to_arrays(key):
        vlist, ilist = parts_geom[key]
        if not vlist or not ilist:
            return np.zeros((0, 7), dtype=np.float32), np.zeros((0,), dtype=np.uint32)
        arr = np.zeros((len(vlist), 7), dtype=np.float32)
        cols = np.zeros(len(vlist), dtype=np.uint32)
        for i, v in enumerate(vlist):
            arr[i, :6] = v[:6]
            cols[i] = v[6]
        arr[:, 6] = cols.view(np.float32)
        return arr, np.array(ilist, dtype=np.uint32)

    body_v, body_i = to_arrays("body")
    glass_v, glass_i = to_arrays("glass")
    if len(body_v) == 0 and len(glass_v) > 0:
        body_v, body_i = glass_v, glass_i
        glass_v, glass_i = np.zeros((0, 7), dtype=np.float32), np.zeros((0,), dtype=np.uint32)

    # Generate 3 LODs for body
    lod0 = (body_v, body_i)
    lod1 = decimate_lod(body_v, body_i, 0.45)
    lod2 = decimate_lod(body_v, body_i, 0.18)

    bmin = body_v[:, :3].min(axis=0).tolist()
    bmax = body_v[:, :3].max(axis=0).tolist()
    if not proxy_boxes:
        proxy_boxes = [(bmin, bmax)]

    anims = [a.get("name", f"clip_{i}") for i, a in enumerate(gltf.get("animations", []))]
    has_skin = len(gltf.get("skins", [])) > 0

    articulated = None
    if cfg.get("category") == "vehicle":
        if cfg.get("role") == "veh_bm21":
            T_c = np.eye(4, dtype=np.float32); T_c[:3, 3] = -cen
            S_m = np.diag([sc, sc, sc, 1.0]).astype(np.float32)
            M_n = T_norm.astype(np.float32)
            def _mat_col_arr(mat_idx, uv_arr, n_v):
                bc = [0.22, 0.27, 0.16, 1.0]; gloss = 0.25; img_arr = None
                if 0 <= mat_idx < len(gltf.get("materials", [])):
                    mdef = gltf["materials"][mat_idx]
                    pbr = mdef.get("pbrMetallicRoughness", {})
                    ext_sg = mdef.get("extensions", {}).get("KHR_materials_pbrSpecularGlossiness", {})
                    bc = ext_sg.get("diffuseFactor", pbr.get("baseColorFactor", bc))
                    rough = float(pbr.get("roughnessFactor", 0.7))
                    gloss = max(0.05, min(0.95, 1.0 - rough))
                    tinfo = ext_sg.get("diffuseTexture", pbr.get("baseColorTexture"))
                    if tinfo and "index" in tinfo:
                        tidx = int(tinfo["index"])
                        if 0 <= tidx < len(gltf.get("textures", [])):
                            sidx = gltf["textures"][tidx].get("source", -1)
                            if 0 <= sidx < len(images):
                                img_arr = images[sidx]
                if img_arr is not None and uv_arr is not None and len(uv_arr) == n_v:
                    th, tw = img_arr.shape[0], img_arr.shape[1]
                    u = np.mod(uv_arr[:, 0], 1.0)
                    v = np.mod(uv_arr[:, 1], 1.0)
                    px = np.clip((u * (tw - 1)).astype(np.int32), 0, tw - 1)
                    py = np.clip((v * (th - 1)).astype(np.int32), 0, th - 1)
                    rgb = img_arr[py, px, :3].astype(np.float32) * np.array(bc[:3], dtype=np.float32)
                else:
                    rgb = np.tile(np.array(bc[:3], dtype=np.float32), (n_v, 1))
                r8 = np.clip(np.round(rgb[:, 0] * 255.0), 0, 255).astype(np.uint32)
                g8 = np.clip(np.round(rgb[:, 1] * 255.0), 0, 255).astype(np.uint32)
                b8 = np.clip(np.round(rgb[:, 2] * 255.0), 0, 255).astype(np.uint32)
                a8 = np.uint32(int(np.clip(gloss * 255.0, 0, 255)))
                return r8 | (g8 << 8) | (b8 << 16) | (a8 << 24)
            articulated = extract_bm21_exact_ultra(gltf, get_acc, _mat_col_arr, M_n)
            if articulated is not None and articulated.get("glass") is not None and len(articulated["glass"][1]) > 0:
                glass_v, glass_i = articulated["glass"]
        if articulated is None:
            articulated = extract_articulated_vehicle(body_v, body_i, detected_parts, cfg.get("role", ""))
        ext_z = bmax[2] - bmin[2]; ext_x = bmax[0] - bmin[0]
        if ext_x > ext_z * 1.15:
            warnings.append(f"forward axis check: width X ({ext_x:.2f}m) > length Z ({ext_z:.2f}m) - verify manifest 'forward'")
    elif cfg.get("role") == "ordnance_rocket_122":
        # Literal ArchGame_Ultra.cpp L5112, 5137: build stowed in-tube rocket (skipping deployed "fin" nodes/meshes)
        # and store it in articulated.chassis so tube rockets fit cleanly inside 122mm steel tubes!
        stowed_v, stowed_i = [], []
        for ni, nname, _, _ in part_nodes:
            mesh = gltf["meshes"][nodes[ni]["mesh"]]
            if "fin" in nname.lower() or "fin" in (mesh.get("name", "") or "").lower():
                continue
            M = T_norm @ world_mats[ni]
            M3 = M[:3, :3]; Nmat = np.linalg.inv(M3).T; det = np.linalg.det(M3)
            for prim in mesh.get("primitives", []):
                if prim.get("mode", 4) != 4 or "POSITION" not in prim.get("attributes", {}): continue
                pos = get_acc(prim["attributes"]["POSITION"]).astype(np.float64)
                nv = len(pos)
                pw = (np.hstack([pos, np.ones((nv, 1))]) @ M.T)[:, :3]
                if "NORMAL" in prim["attributes"]:
                    nrm = get_acc(prim["attributes"]["NORMAL"]).astype(np.float64)
                    nw = nrm @ Nmat.T
                    nl = np.linalg.norm(nw, axis=1, keepdims=True)
                    nw = np.where(nl > 1e-8, nw / np.maximum(nl, 1e-8), np.array([0.0, 1.0, 0.0]))
                else:
                    nw = np.tile(np.array([[0.0, 1.0, 0.0]]), (nv, 1))
                idx = get_acc(prim["indices"]).astype(np.uint32) if "indices" in prim else np.arange(nv, dtype=np.uint32)
                if det < 0: idx = idx.reshape(-1, 3)[:, [0, 2, 1]].reshape(-1)
                mat_i = prim.get("material", -1)
                mat = gltf["materials"][mat_i] if mat_i >= 0 else {}
                pbr = mat.get("pbrMetallicRoughness", {})
                bcf = pbr.get("baseColorFactor") or [0.28, 0.32, 0.22, 1.0]
                col_u32 = pack_rgba(bcf[0], bcf[1], bcf[2], 0.35)
                cols = np.full(nv, col_u32, dtype=np.uint32)
                va = np.column_stack([pw.astype(np.float32), nw.astype(np.float32), cols.view(np.float32)]).astype(np.float32)
                base = sum(len(x) for x in stowed_v)
                stowed_v.append(va)
                stowed_i.append(idx + base)
        if stowed_v:
            sv = np.vstack(stowed_v).astype(np.float32)
            si = np.concatenate(stowed_i).astype(np.uint32)
            articulated = {"chassis": (sv, si), "wheels": [], "turret": None, "pod": None, "tubes": None}
    return {
        "articulated": articulated,
        "lods": [lod0, lod1, lod2],
        "glass": (glass_v, glass_i),
        "bmin": bmin, "bmax": bmax,
        "proxy_boxes": proxy_boxes,
        "parts": detected_parts,
        "anims": anims,
        "has_skin": has_skin,
        "tex_sizes": tex_sizes,
        "warnings": warnings,
        "node_count": len(part_nodes),
    }




BM21_NODE_PARTS = {212: 1, 254: 2, 226: 3, 268: 4, 240: 5, 282: 6, 393: 7, 399: 8}

def extract_bm21_exact_ultra(gltf, read_acc_fn, mat_col_fn, M_norm):
    """Literal port of ArchGame_Ultra.cpp L5357-5555 for -21___bm-21_grad.glb:
    Splits exact node indices 212/254/226/268/240/282 (6 wheels), 393 (turntable),
    399 (40-tube pod), 394 (turretPivot), 427/429 (podPivot), separates transparent
    cab glass, and runs 40-tube extraction ONLY on the largest primitive (rackIdx)
    of node 399 — matching ArchGame_Ultra.cpp L5485-5558 verbatim!"""
    nodes = gltf.get("nodes", [])
    if len(nodes) < 430:
        return None
    meshes = gltf.get("meshes", [])
    mats = gltf.get("materials", [])
    part_v = {k: [] for k in range(9)}
    part_i = {k: [] for k in range(9)}
    glass_v_list, glass_i_list = [], []
    pod_prims = []  # Individual primitives of node 399 (for rackIdx exact 40-tube extraction)
    n394_pts, trun_pts = [], []

    def visit(nidx, parent_m, cur_part, in_trun):
        if nidx < 0 or nidx >= len(nodes): return
        n = nodes[nidx]
        wm = parent_m @ node_mat(n)
        pcode = BM21_NODE_PARTS.get(nidx, cur_part)
        trun_now = in_trun or (nidx in (427, 429))
        if "mesh" in n:
            mesh = meshes[n["mesh"]]
            nname = n.get("name", "")
            mname_mesh = mesh.get("name", "")
            for prim in mesh.get("primitives", []):
                attrs = prim.get("attributes", {})
                if "POSITION" not in attrs: continue
                pos = read_acc_fn(attrs["POSITION"]).astype(np.float32)
                if len(pos) == 0: continue
                ones = np.ones((len(pos), 1), dtype=np.float32)
                wp = (np.hstack([pos, ones]) @ wm.T)[:, :3]
                wp_n = (np.hstack([wp, ones]) @ M_norm.T)[:, :3]
                if "NORMAL" in attrs:
                    nor = read_acc_fn(attrs["NORMAL"]).astype(np.float32)
                    wn = nor @ wm[:3, :3].T @ M_norm[:3, :3].T
                else:
                    wn = np.tile(np.array([0, 1, 0], dtype=np.float32), (len(pos), 1))
                nl = np.linalg.norm(wn, axis=1, keepdims=True)
                wn = np.where(nl > 1e-6, wn / np.maximum(nl, 1e-6), np.array([0, 1, 0], dtype=np.float32))
                if nidx == 394: n394_pts.append(wp_n)
                if trun_now: trun_pts.append(wp_n)
                uv = read_acc_fn(attrs["TEXCOORD_0"]).astype(np.float32) if "TEXCOORD_0" in attrs else None
                mat_i = prim.get("material", -1)
                mat_d = mats[mat_i] if 0 <= mat_i < len(mats) else {}
                is_gl = (pcode == 0) and is_glass_mat(mat_d, nname, mname_mesh)
                if is_gl:
                    cols = np.full(len(pos), pack_rgba(0.50, 0.65, 0.76, 0.96), dtype=np.uint32)
                else:
                    cols = mat_col_fn(mat_i, uv, len(pos))
                v_arr = np.column_stack([wp_n, wn, cols.view(np.float32)]).astype(np.float32)
                if "indices" in prim:
                    idx = read_acc_fn(prim["indices"]).reshape(-1).astype(np.uint32)
                else:
                    idx = np.arange(len(pos), dtype=np.uint32)
                if is_gl:
                    base = sum(len(x) for x in glass_v_list)
                    glass_v_list.append(v_arr)
                    glass_i_list.append(idx + base)
                else:
                    if pcode == 8:
                        pod_prims.append((v_arr.copy(), idx.copy()))
                    base = sum(len(x) for x in part_v[pcode])
                    part_v[pcode].append(v_arr)
                    part_i[pcode].append(idx + base)
        for ch in n.get("children", []):
            visit(int(ch), wm, pcode, trun_now)

    si = gltf.get("scene", 0)
    scenes = gltf.get("scenes", [])
    if scenes:
        for rn in scenes[si].get("nodes", []):
            visit(int(rn), np.eye(4, dtype=np.float32), 0, False)

    def cat_part(k, shift=None):
        if not part_v[k]: return np.zeros((0, 7), dtype=np.float32), np.zeros((0,), dtype=np.uint32)
        va = np.vstack(part_v[k]).astype(np.float32)
        ia = np.concatenate(part_i[k]).astype(np.uint32)
        if shift is not None:
            va[:, :3] -= shift
        return va, ia

    if not part_v[0] or not part_v[8] or not part_v[1]:
        return None
    chassis = cat_part(0)
    bm_glass = None
    if glass_v_list:
        bm_glass = (np.vstack(glass_v_list).astype(np.float32), np.concatenate(glass_i_list).astype(np.uint32))
    wheels = []
    for wi in range(6):
        va, ia = cat_part(wi + 1)
        if len(va) == 0: continue
        mn, mx = va[:, :3].min(axis=0), va[:, :3].max(axis=0)
        ctr = (mn + mx) * 0.5
        rad = float((mx[1] - mn[1]) * 0.5)
        va[:, :3] -= ctr
        wheels.append({"center": ctr.tolist(), "radius": rad, "is_front": (wi < 2), "mesh": (va, ia)})
    if n394_pts:
        a = np.vstack(n394_pts); t_piv = ((a.min(axis=0) + a.max(axis=0)) * 0.5).astype(np.float32)
    else:
        t_piv = np.array([0.0, 2.20, 2.60], dtype=np.float32)
    if trun_pts:
        a = np.vstack(trun_pts); p_piv = ((a.min(axis=0) + a.max(axis=0)) * 0.5).astype(np.float32)
    else:
        p_piv = np.array([0.0, 2.13, 3.21], dtype=np.float32)
    turret = cat_part(7, shift=t_piv)
    pod = cat_part(8, shift=p_piv)

    # Literal ArchGame_Ultra.cpp L5485-5488: extract 40 tubes from the SINGLE LARGEST primitive (rackIdx) of node 399!
    tubes = None
    if pod_prims:
        rack_v, rack_i = max(pod_prims, key=lambda pr: len(pr[0]))
        rack_v = rack_v.copy()
        rack_v[:, :3] -= p_piv
        tubes = extract_exact_40_tubes(rack_v, rack_i)
    if tubes is None:
        tubes = extract_exact_40_tubes(*pod)
    return {
        "chassis": chassis, "wheels": wheels,
        "turret": turret, "turret_pivot": t_piv.tolist(),
        "pod": pod, "pod_pivot": p_piv.tolist(),
        "tubes": tubes, "glass": bm_glass,
    }

def extract_exact_40_tubes(pod_v: np.ndarray, pod_i: np.ndarray):
    """Literal port of ArchGame_Ultra.cpp L5480-5558: extracts exact 40 steel launch tube axes
    (front muzzle, rear breech, unit direction, restPitchRad) from launcherPod cylinder islands."""
    if pod_v is None or len(pod_v) == 0 or len(pod_i) < 3:
        return None
    pts = pod_v[:, :3]
    q = np.round(pts * 2000.0).astype(np.int64)
    # Exact tuple uniqueness (matches std::map<std::tuple<int,int,int>,int> — zero negative-int XOR collision!)
    _, inv = np.unique(q, axis=0, return_inverse=True)
    n_u = int(inv.max()) + 1
    parent = list(range(n_u))
    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    tris = pod_i.reshape(-1, 3)
    for a, b, c in tris:
        ra, rb, rc = find(int(inv[a])), find(int(inv[b])), find(int(inv[c]))
        if ra != rb: parent[rb] = ra
        if ra != rc: parent[rc] = ra
    comp_pts = {}
    for vi in range(len(pts)):
        r = find(int(inv[vi]))
        comp_pts.setdefault(r, []).append(pts[vi])
    found = []
    for r, plist in comp_pts.items():
        if len(plist) < 12:
            continue
        arr = np.asarray(plist, dtype=np.float32)
        zmin, zmax = float(arr[:, 2].min()), float(arr[:, 2].max())
        if zmax - zmin < 2.0:
            continue
        fmask = arr[:, 2] < zmin + 0.15
        rmask = arr[:, 2] > zmax - 0.15
        if not np.any(fmask) or not np.any(rmask):
            continue
        fp = arr[fmask].mean(axis=0)
        rp = arr[rmask].mean(axis=0)
        d = fp - rp
        L = float(np.linalg.norm(d))
        if L > 2.0:
            dx = float(arr[:, 0].max() - arr[:, 0].min())
            found.append((arr.mean(axis=0), fp, rp, d / L, L, dx))
    if len(found) > 40:
        # Filter to 122mm tube cross-section width (~0.12-0.22m) if extra cradle rails were present
        cand = [x for x in found if 0.08 <= x[5] <= 0.28]
        if len(cand) == 40:
            found = cand
    if len(found) != 40:
        return None
    # Sort 4 rows (top -> bottom) x 10 cols (left -> right)
    found.sort(key=lambda x: -float(x[0][1]))
    for row in range(4):
        found[row*10:(row+1)*10] = sorted(found[row*10:(row+1)*10], key=lambda x: float(x[0][0]))
    pitch_sum = sum(float(np.arcsin(np.clip(x[3][1], -1.0, 1.0))) for x in found)
    return {
        "rest_pitch": pitch_sum / 40.0,
        "front": [x[1].tolist() for x in found],
        "rear":  [x[2].tolist() for x in found],
        "dir":   [x[3].tolist() for x in found],
    }

def extract_articulated_vehicle(body_v: np.ndarray, body_i: np.ndarray, detected_parts: list, role: str):
    """Split a vehicle mesh into chassis + centered wheels (+ optional turretBase/launcherPod).
    Uses topological connected-component clustering (like ArchGame_Ultra.cpp) so even merged
    vehicle GLBs get individually rolling and steering wheels!"""
    if len(body_v) == 0 or len(body_i) < 3:
        return None
    pts = body_v[:, :3]
    # 1. Quantize vertices on 1.5 cm grid and union-find triangle islands
    q = np.round(pts * 500.0).astype(np.int64)  # 2mm weld grid (exact ArchGame_Ultra.cpp — prevents welding wheels to fenders!)
    keys = (q[:, 0] << 40) ^ (q[:, 1] << 20) ^ q[:, 2]
    uniq, inv = np.unique(keys, return_inverse=True)
    n_grid = len(uniq)
    parent = list(range(n_grid))
    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    tris = body_i.reshape(-1, 3)
    for a, b, c in tris:
        ra, rb, rc = find(int(inv[a])), find(int(inv[b])), find(int(inv[c]))
        if ra != rb: parent[rb] = ra
        if ra != rc: parent[rc] = ra

    comps = {}
    for ti, (a, b, c) in enumerate(tris):
        r = find(int(inv[a]))
        comps.setdefault(r, []).append(ti)

    # Identify wheel islands by geometry (ground-touching, symmetric in X, nearly circular in YZ)
    wheel_tris_list = []
    chassis_tris = []
    max_wheels = 6 if role == "veh_bm21" else 4
    bmin = pts.min(axis=0); bmax = pts.max(axis=0)
    veh_w = max(0.5, float(bmax[0] - bmin[0]))
    veh_h = max(0.5, float(bmax[1] - bmin[1]))

    # Sort islands by lowest Y then outer X so real wheels win
    cand_wheels = []
    other_islands = []
    for r, tlist in comps.items():
        idx_flat = tris[tlist].reshape(-1)
        p = pts[idx_flat]
        mn = p.min(axis=0); mx = p.max(axis=0)
        sz = mx - mn
        ctr = (mn + mx) * 0.5
        is_w = (mn[1] < 0.42 and 0.35 <= sz[1] <= 1.65 and abs(sz[1] - sz[2]) <= 0.45
                and abs(ctr[0]) >= veh_w * 0.22 and sz[0] <= veh_w * 0.48 and len(tlist) >= 8)
        if is_w:
            cand_wheels.append((mn[1], -len(tlist), tlist, ctr, float(sz[1] * 0.5)))
        else:
            other_islands.append((tlist, mn, mx, ctr, sz))

    cand_wheels.sort(key=lambda x: (x[0], x[1]))
    chosen_wheels = cand_wheels[:max_wheels]
    for extra in cand_wheels[max_wheels:]:
        other_islands.append((extra[2], None, None, extra[3], None))

    # For BM-21, also detect upper-rear launcher pod island if present
    pod_tris = []
    for tlist, mn, mx, ctr, sz in other_islands:
        if role == "veh_bm21" and mn is not None and ctr[1] > veh_h * 0.52 and ctr[2] > 0.2 and sz[2] > 1.5 and not pod_tris:
            pod_tris.extend(tlist)
        else:
            chassis_tris.extend(tlist)

    def build_sub(tlist, shift=None):
        if not tlist:
            return np.zeros((0, 7), dtype=np.float32), np.zeros((0,), dtype=np.uint32)
        sub_i = tris[tlist].reshape(-1)
        u_v, new_i = np.unique(sub_i, return_inverse=True)
        sub_v = body_v[u_v].copy()
        if shift is not None:
            sub_v[:, 0] -= shift[0]
            sub_v[:, 1] -= shift[1]
            sub_v[:, 2] -= shift[2]
        return sub_v.astype(np.float32), new_i.astype(np.uint32)

    if len(chosen_wheels) < 2:
        return None

    chassis_mesh = build_sub(chassis_tris)
    wheels = []
    for _, _, tlist, ctr, rad in chosen_wheels:
        w_mesh = build_sub(tlist, shift=ctr)
        wheels.append({
            "center": [float(ctr[0]), float(ctr[1]), float(ctr[2])],
            "radius": float(rad),
            "is_front": bool(ctr[2] < 0.0),
            "mesh": w_mesh,
        })
    pod_mesh = None; pod_pivot = [0.0, 2.13, 3.21]
    if pod_tris:
        p_pts = pts[tris[pod_tris].reshape(-1)]
        pmn = p_pts.min(axis=0); pmx = p_pts.max(axis=0)
        pod_pivot = [0.0, float(pmn[1] + 0.15), float((pmn[2] + pmx[2]) * 0.5)]
        pod_mesh = build_sub(pod_tris, shift=pod_pivot)

    return {
        "chassis": chassis_mesh,
        "wheels": wheels,
        "turret": None,
        "turret_pivot": [0.0, 2.20, 2.60],
        "pod": pod_mesh,
        "pod_pivot": pod_pivot,
        "tubes": extract_exact_40_tubes(*pod_mesh) if pod_mesh is not None else None,
    }

def serialize_asset_block(res: dict) -> bytes:
    """Binary payload for one asset inside models.pak (ZERO original strings!)."""
    buf = bytearray()
    # Bounds (6 floats), flags (bit0=has_skin), anim_count, proxy_count, part_count
    flags = 1 if res["has_skin"] else 0
    buf += struct.pack("<6f4I", *res["bmin"], *res["bmax"], flags, len(res["anims"]), len(res["proxy_boxes"]), len(res["parts"]))
    for mn, mx in res["proxy_boxes"]:
        buf += struct.pack("<6f", *mn, *mx)
    for ptag, _, _, pcen, phalf in res["parts"]:
        buf += struct.pack("<I6f", ptag, *pcen, *phalf)
    # 3 body LODs + 1 glass mesh = 4 submeshes
    submeshes = list(res["lods"]) + [res["glass"]]
    for v_arr, i_arr in submeshes:
        nv, ni = len(v_arr), len(i_arr)
        buf += struct.pack("<II", nv, ni)
        if nv > 0:
            buf += v_arr.astype("<f4").tobytes()
        if ni > 0:
            buf += i_arr.astype("<u4").tobytes()
    art = res.get("articulated")
    if art is not None:
        buf += struct.pack("<I", 1)
        def write_mesh(v_arr, i_arr):
            nv, ni = len(v_arr), len(i_arr)
            buf.extend(struct.pack("<II", nv, ni))
            if nv > 0: buf.extend(v_arr.astype("<f4").tobytes())
            if ni > 0: buf.extend(i_arr.astype("<u4").tobytes())
        write_mesh(*art["chassis"])
        buf += struct.pack("<I", len(art["wheels"]))
        for w in art["wheels"]:
            buf += struct.pack("<3ffI", *w["center"], w["radius"], 1 if w["is_front"] else 0)
            write_mesh(*w["mesh"])
        if art.get("turret") is not None:
            buf += struct.pack("<I3f", 1, *art["turret_pivot"])
            write_mesh(*art["turret"])
        else:
            buf += struct.pack("<I", 0)
        if art.get("pod") is not None:
            buf += struct.pack("<I3f", 1, *art["pod_pivot"])
            write_mesh(*art["pod"])
        else:
            buf += struct.pack("<I", 0)
        if art.get("tubes") is not None:
            tb = art["tubes"]
            buf += struct.pack("<If", 1, tb["rest_pitch"])
            for ti in range(40):
                buf += struct.pack("<9f", *tb["front"][ti], *tb["rear"][ti], *tb["dir"][ti])
        else:
            buf += struct.pack("<I", 0)
    else:
        buf += struct.pack("<I", 0)
    return bytes(buf)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True)
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--report", required=True)
    ap.add_argument("--idmap", required=True)
    ap.add_argument("--credits", required=True)
    args = ap.parse_args()

    src_dir = Path(args.src)
    manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8"))
    skip_pats = [s.lower() for s in manifest.get("skip_patterns", [])]
    tex_large = int(manifest.get("texture_max_large", 2048))
    tex_small = int(manifest.get("texture_max_small", 1024))
    asset_defs = manifest.get("assets", [])

    glb_files = sorted(src_dir.rglob("*.glb"))
    report_lines = ["=== ArchGame Phase 6 Asset Pipeline Report ===", f"Source: {src_dir}", f"Found {len(glb_files)} raw .glb file(s)", ""]
    id_map_lines = ["# PRIVATE ID MAP (DO NOT SHIP IN RELEASE ZIP)", "# opaque_id_hex | role_hash_hex | role | original_file"]
    credits_lines = ["ArchGame 3D Model Credits (generated from assets_src/models/manifest.json)", ""]

    matched_roles = set()
    cooked_entries = []  # (role_hash, op_id, role_name, orig_name, raw_block, comp_block, crc, res)
    unknown_idx = 0

    for gf in glb_files:
        low = gf.name.lower()
        rel = str(gf.relative_to(src_dir))
        if any(sp in low for sp in skip_pats):
            report_lines.append(f"[SKIP] {rel} (matched skip_patterns: tree or map building)")
            continue
        # Match manifest entry (longest match pattern wins so rpg-7-animated beats rpg-7, 2003_gmc_yukon beats gmc_yukon)
        best_def = None; best_len = 0
        for ad in asset_defs:
            for pat in ad.get("match", []):
                if pat.lower() in low and len(pat) > best_len:
                    best_def = ad; best_len = len(pat)
        if best_def is None:
            unknown_idx += 1
            best_def = {"role": f"prop_{unknown_idx}", "category": "prop", "usage": "Auto-detected custom prop", "target_size": 0.0, "ground_pivot": True, "author": "", "source": "", "license": ""}
        if best_def.get("skip", False):
            report_lines.append(f"[SKIP] {rel} (skip=true in manifest)")
            continue

        role = best_def["role"]
        matched_roles.add(role)
        tcap = tex_small if best_def.get("category") in ("weapon", "ordnance", "prop") else tex_large
        try:
            res = process_glb(gf, best_def, tcap)
        except Exception as ex:
            report_lines.append(f"[ERROR] {rel} ({role}): {ex}")
            continue

        raw_blk = serialize_asset_block(res)
        comp = zlib.compress(raw_blk, level=6)
        rhash = fnv1a_64(role)
        oid = opaque_id(role + ":" + rel)
        obf = xor_obfuscate(comp, rhash)
        crc = zlib.crc32(raw_blk) & 0xFFFFFFFF
        cooked_entries.append((rhash, oid, role, rel, len(raw_blk), obf, crc, res))

        id_map_lines.append(f"0x{oid:016x} | 0x{rhash:016x} | {role} | {rel}")
        l0, l1, l2 = [len(x[1]) // 3 for x in res["lods"]]
        g_tris = len(res["glass"][1]) // 3
        ext = [round(res["bmax"][k] - res["bmin"][k], 2) for k in range(3)]
        report_lines.append(f"[OK] {role} <- {rel}")
        report_lines.append(f"     Usage: {best_def.get('usage', '')}")
        report_lines.append(f"     LOD tris: LOD0={l0} | LOD1={l1} | LOD2={l2} | glass={g_tris}")
        report_lines.append(f"     Bounds (m): X={ext[0]} Y={ext[1]} Z={ext[2]} | Proxy boxes: {len(res['proxy_boxes'])}")
        report_lines.append(f"     Textures: {', '.join(res['tex_sizes']) if res['tex_sizes'] else 'none (solid PBR)'}")
        if res["parts"]:
            pdesc = ", ".join(f"{p[1]}({p[2]})" for p in res["parts"][:12])
            report_lines.append(f"     Detected parts: {pdesc}")
        if res.get("articulated") is not None:
            art = res["articulated"]
            report_lines.append(f"     [ARTICULATED VEHICLE] forward=-Z | chassis_tris={len(art['chassis'][1])//3} | wheels={len(art['wheels'])} | pod={'YES' if art.get('pod') else 'NO'}")
            for wi, w in enumerate(art["wheels"]):
                c = w["center"]
                report_lines.append(f"       wheel[{wi}]: {'FRONT-STEER' if w['is_front'] else 'REAR-DRIVE '} center=({c[0]:+.2f},{c[1]:+.2f},{c[2]:+.2f}) radius={w['radius']:.2f}m tris={len(w['mesh'][1])//3}")
        if res["has_skin"] or res["anims"]:
            report_lines.append(f"     Rig/Anims: skin={res['has_skin']} clips={res['anims']}")
        if res["warnings"]:
            report_lines.append(f"     Warnings: {', '.join(res['warnings'])}")
        report_lines.append(f"     Packed size: {len(obf)/1024:.1f} KB (uncompressed {len(raw_blk)/1024:.1f} KB)")

        # Credits check
        au, so, li = best_def.get("author",""), best_def.get("source",""), best_def.get("license","")
        if not au or not so or not li:
            report_lines.append(f"     [CREDITS WARN] Empty author/source/license in manifest.json for {role}")
        credits_lines.append(f"- {role}: Author={au or 'TBD'} | Source={so or 'TBD'} | License={li or 'TBD'}")

    # Report missing manifest roles (non-fatal!)
    missing = [ad["role"] for ad in asset_defs if ad["role"] not in matched_roles and not ad.get("skip", False)]
    if missing:
        report_lines.append("")
        report_lines.append(f"[MISSING - WILL USE PROCEDURAL FALLBACK] ({len(missing)} roles): {', '.join(missing)}")

    # Write models.pak: Magic(8) + Ver(4) + Count(4) + TOC[count * (roleHash:8, opaqueId:8, offset:8, compSize:4, rawSize:4, crc32:4)] + blocks
    toc_entry_sz = 36
    header_sz = 16 + len(cooked_entries) * toc_entry_sz
    out_pak = bytearray()
    out_pak += PAK_MAGIC + struct.pack("<II", PAK_VERSION, len(cooked_entries))
    cur_off = header_sz
    for rhash, oid, _, _, raw_sz, obf, crc, _ in cooked_entries:
        out_pak += struct.pack("<QQQIII", rhash, oid, cur_off, len(obf), raw_sz, crc)
        cur_off += len(obf)
    for _, _, _, _, _, obf, _, _ in cooked_entries:
        out_pak += obf

    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    Path(args.out).write_bytes(out_pak)
    Path(args.report).parent.mkdir(parents=True, exist_ok=True)
    report_lines.append("")
    report_lines.append(f"TOTAL PAK: {len(cooked_entries)} assets, {len(out_pak)/1024:.1f} KB -> {args.out}")
    report_text = "\n".join(report_lines) + "\n"
    Path(args.report).write_text(report_text, encoding="utf-8")
    Path(args.idmap).write_text("\n".join(id_map_lines) + "\n", encoding="utf-8")
    Path(args.credits).write_text("\n".join(credits_lines) + "\n", encoding="utf-8")
    print(report_text)

if __name__ == "__main__":
    main()
