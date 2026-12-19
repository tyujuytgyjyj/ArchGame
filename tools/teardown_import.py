#!/usr/bin/env python3
"""Teardown XML + MagicaVoxel .vox importer for SINK (ArchGame).

Converts a Teardown mod directory (e.g. Voxel Plaza v1.9) into a native SINK
0.10 m voxel world (`voxels.pak`, `world.manifest`, `materials.bin`, `terrain.bin`,
`buildings.bin`, `roads.bin`, `props.bin`, `scatter.bin`, `poi.bin`,
`preview.ppm`, `map.json`) plus `scene.json` containing scripts, entities,
bodies, joints, lights, triggers, locations, environment, and spawnpoint.
"""

import argparse
import json
import math
import os
import struct
import sys
import time
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path

import numpy as np

_THIS_DIR = os.path.dirname(os.path.abspath(__file__))
_CITYGEN_DIR = os.path.abspath(os.path.join(_THIS_DIR, "citygen"))
_MAPGEN_DIR = os.path.abspath(os.path.join(_THIS_DIR, "mapgen"))
for _d in (_CITYGEN_DIR, _MAPGEN_DIR):
    if _d not in sys.path:
        sys.path.insert(0, _d)

import materials as M
import voxio
import common as C

VOXEL = 0.10
voxio.VOXEL = VOXEL
C.VOXEL = VOXEL

CHUNK = voxio.CHUNK          # 32
REGION_CHUNKS = voxio.REGION_CHUNKS  # 8
REGION_VOX = voxio.REGION_VOX        # 256 (= 25.6 m at 0.10 m/vox)

DEFAULT_ACTIVE_LAYERS = {
    "Sunny",
    "street_props",
    "trees",
    "chopper",
    "parkedcars",
    "carsonroad",
}

# Teardown material name -> SINK material ID (from materials.py)
TD_MAT_MAP = {
    "concrete": M.MAT["concrete"],
    "masonry": M.MAT["brick"],
    "brick": M.MAT["brick"],
    "plaster": M.MAT["plaster"],
    "wood": M.MAT["wood"],
    "glass": M.MAT["glass"],
    "metal": M.MAT["steel"],
    "heavymetal": M.MAT["steel"],
    "unbreakable": M.MAT["foundation"],
    "rock": M.MAT["stone"],
    "stone": M.MAT["stone"],
    "dirt": M.MAT["soil"],
    "soil": M.MAT["soil"],
    "foliage": M.MAT["foliage"],
    "plastic": M.MAT["rubber_plastic"],
    "ice": M.MAT["glass"],
    "snow": M.MAT["plaster"],
    "asphalt": M.MAT["asphalt"],
    "water": M.MAT["water_decor"],
}


def layer_active(layer_str: str, active: set) -> bool:
    if not layer_str:
        return True
    tokens = layer_str.split()
    pos = [t for t in tokens if not t.startswith("-")]
    neg = [t[1:] for t in tokens if t.startswith("-")]
    for n in neg:
        if n in active:
            return False
    if pos:
        return any(p in active for p in pos)
    return True


def parse_vec3(s: str, default=(0.0, 0.0, 0.0)):
    if not s:
        return np.array(default, dtype=np.float64)
    parts = [float(x) for x in s.replace(",", " ").split()]
    while len(parts) < 3:
        parts.append(0.0)
    return np.array(parts[:3], dtype=np.float64)


def euler_yxz_matrix(rot_deg: np.ndarray) -> np.ndarray:
    """Teardown rot='rx ry rz' degrees -> 3x3 rotation matrix R = Ry(ry) * Rx(rx) * Rz(rz)."""
    rx, ry, rz = np.radians(rot_deg)
    cx, sx = math.cos(rx), math.sin(rx)
    cy, sy = math.cos(ry), math.sin(ry)
    cz, sz = math.cos(rz), math.sin(rz)
    Rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]], dtype=np.float64)
    Ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]], dtype=np.float64)
    Rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]], dtype=np.float64)
    return Ry @ Rx @ Rz


def make_xform(pos_deg_rot):
    pos, rot = pos_deg_rot
    M4 = np.eye(4, dtype=np.float64)
    M4[:3, :3] = euler_yxz_matrix(rot)
    M4[:3, 3] = pos
    return M4


def parse_color(s: str):
    if not s:
        return (200, 200, 200)
    parts = [float(x) for x in s.split()]
    while len(parts) < 3:
        parts.append(parts[-1] if parts else 0.8)
    # Teardown XML colors are 0..1 floats (or occasionally >1)
    if max(parts[:3]) <= 1.0:
        return tuple(int(max(0, min(255, round(c * 255.0)))) for c in parts[:3])
    return tuple(int(max(0, min(255, round(c)))) for c in parts[:3])


# ---------------------------------------------------------------- .vox parser --
def _read_dict(buf: bytes, off: int):
    n = struct.unpack_from("<i", buf, off)[0]
    off += 4
    d = {}
    for _ in range(n):
        kl = struct.unpack_from("<i", buf, off)[0]
        off += 4
        k = buf[off:off + kl].decode("utf-8", "replace")
        off += kl
        vl = struct.unpack_from("<i", buf, off)[0]
        off += 4
        v = buf[off:off + vl].decode("utf-8", "replace")
        off += vl
        d[k] = v
    return d, off


def _decode_mv_rot(r_byte: int) -> np.ndarray:
    r0 = r_byte & 3
    r1 = (r_byte >> 2) & 3
    r2 = 3 - r0 - r1
    M3 = np.zeros((3, 3), dtype=np.float64)
    if r0 < 3 and r1 < 3 and 0 <= r2 < 3 and r0 != r1:
        M3[0, r0] = -1.0 if (r_byte & 16) else 1.0
        M3[1, r1] = -1.0 if (r_byte & 32) else 1.0
        M3[2, r2] = -1.0 if (r_byte & 64) else 1.0
        return M3
    return np.eye(3, dtype=np.float64)


class VoxAsset:
    def __init__(self, path: Path):
        self.path = path
        data = path.read_bytes()
        assert data[:4] == b"VOX ", f"Bad VOX magic: {path}"

        def read_chunks(off, end):
            out = []
            while off < end:
                cid = data[off:off + 4].decode("ascii", "replace")
                csize, chsize = struct.unpack_from("<II", data, off + 4)
                cstart = off + 12
                cend = cstart + csize
                children = read_chunks(cend, cend + chsize) if chsize > 0 else []
                out.append((cid, data[cstart:cend], children))
                off = cend + chsize
            return out

        main_c = read_chunks(8, len(data))[0][2]
        self.sizes = []
        self.models = []  # list of ndarray (N, 4) uint8 [vx, vy, vz, cidx]
        self.rgba = [(200, 200, 200, 255)] * 256
        self.matl = {}  # id -> dict
        self.trns = {}
        self.grps = {}
        self.shps = {}
        self.named = {}  # name -> node_id

        for cid, buf, _ in main_c:
            if cid == "SIZE":
                self.sizes.append(struct.unpack_from("<iii", buf, 0))
            elif cid == "XYZI":
                nv = struct.unpack_from("<i", buf, 0)[0]
                arr = np.frombuffer(buf, dtype=np.uint8, count=nv * 4, offset=4).reshape(nv, 4).copy()
                self.models.append(arr)
            elif cid == "RGBA":
                cols = np.frombuffer(buf, dtype=np.uint8, count=256 * 4).reshape(256, 4)
                for i in range(255):
                    self.rgba[i + 1] = tuple(int(x) for x in cols[i])
            elif cid == "MATL":
                mid = struct.unpack_from("<i", buf, 0)[0]
                mdict, _ = _read_dict(buf, 4)
                self.matl[mid] = mdict
            elif cid == "nTRN":
                nid = struct.unpack_from("<i", buf, 0)[0]
                ndict, off = _read_dict(buf, 4)
                child, res, lid, nf = struct.unpack_from("<iiii", buf, off)
                off += 16
                fdict, off = _read_dict(buf, off) if nf > 0 else ({}, off)
                self.trns[nid] = (ndict, child, fdict)
                if "_name" in ndict:
                    self.named[ndict["_name"]] = nid
            elif cid == "nGRP":
                nid = struct.unpack_from("<i", buf, 0)[0]
                ndict, off = _read_dict(buf, 4)
                nc = struct.unpack_from("<i", buf, off)[0]
                off += 4
                cids = struct.unpack_from(f"<{nc}i", buf, off)
                self.grps[nid] = cids
                if "_name" in ndict:
                    self.named[ndict["_name"]] = nid
            elif cid == "nSHP":
                nid = struct.unpack_from("<i", buf, 0)[0]
                ndict, off = _read_dict(buf, 4)
                nm = struct.unpack_from("<i", buf, off)[0]
                off += 4
                mids = []
                for _ in range(nm):
                    mid = struct.unpack_from("<i", buf, off)[0]
                    off += 4
                    _, off = _read_dict(buf, off)
                    mids.append(mid)
                self.shps[nid] = mids
                if "_name" in ndict:
                    self.named[ndict["_name"]] = nid

        # Cache material info per palette index 1..255
        self.pal_props = {}
        for idx in range(1, 256):
            r, g, b, a = self.rgba[idx]
            md = self.matl.get(idx, {})
            mtype = md.get("_type", "_diffuse")
            rough = float(md.get("_rough", "0.8"))
            emit = float(md.get("_emit", "0.0"))
            flux = float(md.get("_flux", "0.0"))
            flags = 0
            emissive = 0
            if mtype == "_glass":
                smat = M.MAT["glass"]
                flags |= M.FLAG_TRANSLUCENT
                rough = min(rough, 0.1)
            elif mtype == "_metal":
                smat = M.MAT["steel"]
                rough = min(rough, 0.5)
            elif mtype == "_emit" or emit > 0.05:
                smat = M.MAT["light"]
                emissive = int(min(255, max(80, (emit * (1.0 + flux) * 180))))
                flags |= M.FLAG_ALWAYS_EMISSIVE
            else:
                # Infer concrete/brick/wood/stone/foliage by hue/saturation if diffuse
                smat = M.MAT["concrete"]
            self.pal_props[idx] = (smat, r, g, b, emissive, int(max(0, min(255, rough * 255))), flags)

    def _collect_mv_points(self, start_node: int):
        """Return (N, 3) float64 points in MV coords and (N,) uint8 color_idx."""
        pts_list = []
        col_list = []

        def walk(nid, M4):
            if nid in self.trns:
                _, child, fd = self.trns[nid]
                R3 = _decode_mv_rot(int(fd["_r"])) if "_r" in fd else np.eye(3, dtype=np.float64)
                t = np.array([float(x) for x in fd["_t"].split()], dtype=np.float64) if "_t" in fd else np.zeros(3)
                T4 = np.eye(4, dtype=np.float64)
                T4[:3, :3] = R3
                T4[:3, 3] = t
                walk(child, M4 @ T4)
            elif nid in self.grps:
                for c in self.grps[nid]:
                    walk(c, M4)
            elif nid in self.shps:
                for mid in self.shps[nid]:
                    if mid >= len(self.models):
                        continue
                    arr = self.models[mid]
                    if len(arr) == 0:
                        continue
                    sx, sy, sz = self.sizes[mid]
                    # MagicaVoxel local model center is (sx//2, sy//2, sz//2)
                    local = arr[:, :3].astype(np.float64) + 0.5 - np.array([sx // 2, sy // 2, sz // 2], dtype=np.float64)
                    R = M4[:3, :3]
                    t = M4[:3, 3]
                    world_mv = local @ R.T + t
                    pts_list.append(world_mv)
                    col_list.append(arr[:, 3])

        if self.trns:
            walk(start_node, np.eye(4, dtype=np.float64))
        elif self.models:
            arr = self.models[0]
            sx, sy, sz = self.sizes[0]
            local = arr[:, :3].astype(np.float64) + 0.5 - np.array([sx // 2, sy // 2, sz // 2], dtype=np.float64)
            pts_list.append(local)
            col_list.append(arr[:, 3])

        if not pts_list:
            return np.zeros((0, 3), dtype=np.float64), np.zeros((0,), dtype=np.uint8)
        return np.vstack(pts_list), np.concatenate(col_list)

    def get_td_points(self, object_name: str = None, is_brush: bool = False):
        """Return (N, 3) float64 points in Teardown Y-up meters and (N,) uint8 color_idx."""
        if object_name and object_name in self.named:
            nid = self.named[object_name]
            # For a named object, ignore its own root _t so it sits at local origin,
            # but PRESERVE its root _r rotation!
            if nid in self.trns:
                _, child, fd = self.trns[nid]
                mv_pts, cols = self._collect_mv_points(child)
                if "_r" in fd and len(mv_pts) > 0:
                    R3 = _decode_mv_rot(int(fd["_r"]))
                    mv_pts = mv_pts @ R3.T
            else:
                mv_pts, cols = self._collect_mv_points(nid)
        else:
            mv_pts, cols = self._collect_mv_points(0)

        if len(mv_pts) == 0:
            return mv_pts, cols

        # MV (X, Y, Z) -> Teardown Y-up (X, Z, -Y) * 0.10 m
        td = np.empty_like(mv_pts)
        td[:, 0] = mv_pts[:, 0] * VOXEL
        td[:, 1] = mv_pts[:, 2] * VOXEL
        td[:, 2] = -mv_pts[:, 1] * VOXEL

        # Teardown <vox> (with or without object=) places bottom-center at (0, 0, 0);
        # brush tiles from [0, size).
        mn = td.min(axis=0)
        mx = td.max(axis=0)
        if is_brush:
            td[:, 0] -= (mn[0] - 0.5 * VOXEL)
            td[:, 1] -= (mn[1] - 0.5 * VOXEL)
            td[:, 2] -= (mn[2] - 0.5 * VOXEL)
        else:
            td[:, 0] -= 0.5 * (mn[0] + mx[0])
            td[:, 1] -= (mn[1] - 0.5 * VOXEL)
            td[:, 2] -= 0.5 * (mn[2] + mx[2])

        return td, cols


class VoxCache:
    def __init__(self, mod_root: Path):
        self.mod_root = mod_root
        self.assets = {}
        self.td_cache = {}

    def resolve_path(self, ref: str) -> Path:
        if ref.startswith("MOD/"):
            return self.mod_root / ref[4:]
        return self.mod_root / ref

    def get_asset(self, ref: str) -> VoxAsset:
        p = self.resolve_path(ref)
        key = str(p)
        if key not in self.assets:
            self.assets[key] = VoxAsset(p)
        return self.assets[key]

    def get_td(self, ref: str, obj: str = None, is_brush: bool = False):
        key = (ref, obj or "", is_brush)
        if key not in self.td_cache:
            asset = self.get_asset(ref)
            self.td_cache[key] = (asset, *asset.get_td_points(obj, is_brush))
        return self.td_cache[key]


# --------------------------------------------------------------- Scene parser --
def parse_scene_and_voxels(mod_root: Path, xml_rel: str, active_layers: set):
    vox_cache = VoxCache(mod_root)
    placed_batches = []  # list of (world_pts_m (N,3) float32, prop_ids (N,) int32)
    prop_palette_map = {}  # (smat, r, g, b, emissive, rough, flags) -> int id
    prop_list = []

    def intern_prop(prop_tuple):
        pid = prop_palette_map.get(prop_tuple)
        if pid is None:
            pid = len(prop_list)
            prop_palette_map[prop_tuple] = pid
            prop_list.append(prop_tuple)
        return pid

    scene_json = {
        "mod_root": str(mod_root),
        "voxel_size": VOXEL,
        "active_layers": sorted(active_layers),
        "environment": {},
        "water": [],
        "spawnpoint": {"pos": [0.0, 5.0, 0.0], "rot": [0.0, 0.0, 0.0]},
        "scripts": [],
        "lights": [],
        "locations": [],
        "triggers": [],
        "bodies": [],
        "joints": [],
    }

    entity_id_counter = 1

    def next_id():
        nonlocal entity_id_counter
        eid = entity_id_counter
        entity_id_counter += 1
        return eid

    def traverse(el, parent_M4, in_dynamic=False):
        if not layer_active(el.attrib.get("layer", ""), active_layers):
            return

        pos = parse_vec3(el.attrib.get("pos", ""))
        rot = parse_vec3(el.attrib.get("rot", ""))
        local_M4 = make_xform((pos, rot))
        world_M4 = parent_M4 @ local_M4
        tag = el.tag

        if tag == "environment":
            scene_json["environment"] = dict(el.attrib)
        elif tag == "water":
            w = dict(el.attrib)
            w["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["water"].append(w)
        elif tag == "spawnpoint":
            scene_json["spawnpoint"] = {
                "name": el.attrib.get("name", ""),
                "pos": world_M4[:3, 3].tolist(),
                "rot": rot.tolist(),
                "tags": el.attrib.get("tags", ""),
            }
        elif tag == "script":
            s = dict(el.attrib)
            s["id"] = next_id()
            s["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["scripts"].append(s)
        elif tag == "light":
            l = dict(el.attrib)
            l["id"] = next_id()
            l["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["lights"].append(l)
        elif tag == "location":
            loc = dict(el.attrib)
            loc["id"] = next_id()
            loc["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["locations"].append(loc)
        elif tag == "trigger":
            tr = dict(el.attrib)
            tr["id"] = next_id()
            tr["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["triggers"].append(tr)
        elif tag == "joint":
            j = dict(el.attrib)
            j["id"] = next_id()
            j["world_pos"] = world_M4[:3, 3].tolist()
            scene_json["joints"].append(j)
        elif tag == "body":
            is_dyn = el.attrib.get("dynamic", "false").lower() == "true" or in_dynamic
            b = dict(el.attrib)
            b["id"] = next_id()
            b["world_pos"] = world_M4[:3, 3].tolist()
            b["dynamic"] = is_dyn
            scene_json["bodies"].append(b)
            for ch in el:
                traverse(ch, world_M4, is_dyn)
            return
        elif tag == "instance":
            fref = el.attrib.get("file", "")
            if fref:
                ipath = vox_cache.resolve_path(fref)
                if ipath.exists():
                    itree = ET.parse(ipath)
                    for ch in itree.getroot():
                        traverse(ch, world_M4, in_dynamic)
            for ch in el:
                traverse(ch, world_M4, in_dynamic)
            return
        elif tag == "vox":
            fref = el.attrib.get("file", "")
            obj = el.attrib.get("object")
            scale = float(el.attrib.get("scale", "1.0"))
            if fref and vox_cache.resolve_path(fref).exists():
                asset, pts, cols = vox_cache.get_td(fref, obj, is_brush=False)
                if len(pts) > 0:
                    if scale != 1.0:
                        pts = pts * scale
                    R = world_M4[:3, :3]
                    t = world_M4[:3, 3]
                    wpts = (pts @ R.T + t).astype(np.float32)
                    # Map colors to interned prop IDs
                    ucols, inv = np.unique(cols, return_inverse=True)
                    pids = np.array([intern_prop(asset.pal_props[int(c) if c > 0 else 1]) for c in ucols], dtype=np.int32)
                    placed_batches.append((wpts, pids[inv]))
        elif tag == "voxbox":
            sz = parse_vec3(el.attrib.get("size", "1 1 1"))
            sx, sy, sz_i = max(1, int(round(sz[0]))), max(1, int(round(sz[1]))), max(1, int(round(sz[2])))
            brush = el.attrib.get("brush", "")
            obj = el.attrib.get("object")
            if brush and vox_cache.resolve_path(brush).exists():
                asset, bpts, bcols = vox_cache.get_td(brush, obj, is_brush=True)
                if len(bpts) > 0:
                    # Convert brush pts to integer voxel grid and tile into (sx, sy, sz_i)
                    bix = np.floor(bpts / VOXEL + 1e-4).astype(np.int32)
                    bx_m = max(1, int(bix[:, 0].max()) + 1)
                    by_m = max(1, int(bix[:, 1].max()) + 1)
                    bz_m = max(1, int(bix[:, 2].max()) + 1)
                    tile = np.zeros((bx_m, by_m, bz_m), dtype=np.uint8)
                    valid = (bix[:, 0] >= 0) & (bix[:, 1] >= 0) & (bix[:, 2] >= 0)
                    tile[bix[valid, 0], bix[valid, 1], bix[valid, 2]] = bcols[valid]
                    gx = np.arange(sx, dtype=np.int32) % bx_m
                    gy = np.arange(sy, dtype=np.int32) % by_m
                    gz = np.arange(sz_i, dtype=np.int32) % bz_m
                    sub = tile[np.ix_(gx, gy, gz)]
                    nz = np.nonzero(sub)
                    if len(nz[0]) > 0:
                        lpts = (np.column_stack(nz).astype(np.float64) + 0.5) * VOXEL
                        R = world_M4[:3, :3]
                        t = world_M4[:3, 3]
                        wpts = (lpts @ R.T + t).astype(np.float32)
                        scols = sub[nz]
                        ucols, inv = np.unique(scols, return_inverse=True)
                        pids = np.array([intern_prop(asset.pal_props[int(c) if c > 0 else 1]) for c in ucols], dtype=np.int32)
                        placed_batches.append((wpts, pids[inv]))
            else:
                mat_name = el.attrib.get("material", "concrete").lower()
                smat = TD_MAT_MAP.get(mat_name, M.MAT["concrete"])
                r, g, b = parse_color(el.attrib.get("color", ""))
                flags = M.FLAG_TRANSLUCENT if mat_name in ("glass", "ice") else 0
                rough = 15 if flags else 210
                pid = intern_prop((smat, r, g, b, 0, rough, flags))
                xs = (np.arange(sx, dtype=np.float64) + 0.5) * VOXEL
                ys = (np.arange(sy, dtype=np.float64) + 0.5) * VOXEL
                zs = (np.arange(sz_i, dtype=np.float64) + 0.5) * VOXEL
                X, Y, Z = np.meshgrid(xs, ys, zs, indexing="ij")
                lpts = np.column_stack((X.ravel(), Y.ravel(), Z.ravel()))
                R = world_M4[:3, :3]
                t = world_M4[:3, 3]
                wpts = (lpts @ R.T + t).astype(np.float32)
                placed_batches.append((wpts, np.full(len(wpts), pid, dtype=np.int32)))

        for ch in el:
            traverse(ch, world_M4, in_dynamic)

    root_xml = ET.parse(mod_root / xml_rel).getroot()
    for ch in root_xml:
        traverse(ch, np.eye(4, dtype=np.float64), False)

    return placed_batches, prop_list, scene_json


def build_palette_256(prop_list, placed_batches):
    """Quantize all used material properties into 255 SINK palette slots (1..255)."""
    counts = np.zeros(len(prop_list), dtype=np.int64)
    for _, pids in placed_batches:
        counts += np.bincount(pids, minlength=len(prop_list))

    # Group by (smat, flags, emissive > 0)
    buckets = {}
    for pid, prop in enumerate(prop_list):
        if counts[pid] == 0:
            continue
        key = (prop[0], prop[6], prop[4] > 0)
        buckets.setdefault(key, []).append(pid)

    entries = [("air", 0, (0, 0, 0), 0, 255, 0)]
    pid_to_pal = np.ones(len(prop_list), dtype=np.uint8)

    total_slots = 255
    # Allocate at least 1 slot per bucket, rest proportional to log(count)
    keys = list(buckets.keys())
    weights = {k: sum(counts[p] for p in buckets[k]) for k in keys}
    tot_w = sum(math.log1p(w) for w in weights.values()) or 1.0
    slots = {k: 1 for k in keys}
    rem = total_slots - len(keys)
    if rem > 0:
        for k in sorted(keys, key=lambda x: weights[x], reverse=True):
            add = int(round(rem * math.log1p(weights[k]) / tot_w))
            slots[k] += add
    # Normalize sum(slots) == 255
    while sum(slots.values()) > 255:
        kmax = max(keys, key=lambda k: slots[k])
        if slots[kmax] > 1:
            slots[kmax] -= 1
        else:
            break
    while sum(slots.values()) < 255:
        kmax = max(keys, key=lambda k: weights[k])
        slots[kmax] += 1

    for k in keys:
        pids = buckets[k]
        k_slots = min(slots[k], len(pids))
        # Sort by popularity, pick top k_slots centroids, map remaining to nearest RGB
        pids_sorted = sorted(pids, key=lambda p: counts[p], reverse=True)
        centroids = pids_sorted[:k_slots]
        cent_rgb = np.array([[prop_list[p][1], prop_list[p][2], prop_list[p][3]] for p in centroids], dtype=np.float32)
        cent_pal = []
        for cp in centroids:
            smat, r, g, b, em, rough, flags = prop_list[cp]
            pal_idx = len(entries)
            entries.append((f"vp_{pal_idx}", smat, (r, g, b), em, rough, flags))
            cent_pal.append(pal_idx)
        for p in pids:
            rgb = np.array([prop_list[p][1], prop_list[p][2], prop_list[p][3]], dtype=np.float32)
            d = np.sum((cent_rgb - rgb) ** 2, axis=1)
            pid_to_pal[p] = cent_pal[int(np.argmin(d))]

    while len(entries) < 256:
        entries.append(("pad", 1, (128, 128, 128), 0, 220, 0))

    return entries, pid_to_pal


def write_materials_custom(path: str, entries):
    with open(path, "wb") as f:
        f.write(b"ACMT")
        f.write(struct.pack("<III", 2, len(M.MATERIALS), 256))
        for (mid, name, dens, hard, strg, flam, snd, deb) in M.MATERIALS:
            nb = name.encode("ascii")[:23]
            f.write(struct.pack("<B23sffffBB2x", mid, nb, float(dens), hard, strg, flam, snd, deb))
        for (pname, mat_id, (r, g, b), em, rough, flags) in entries[:256]:
            nb = pname.encode("ascii")[:23]
            f.write(struct.pack("<B3BBBB23s", mat_id, r, g, b, em, rough, flags, nb))


def write_voxel_plaza(mod_root: Path, out_dir: Path, xml_rel="level.xml"):
    t0 = time.time()
    out_dir.mkdir(parents=True, exist_ok=True)
    print(f"[1/4] Parsing {mod_root / xml_rel}...")
    placed_batches, prop_list, scene_json = parse_scene_and_voxels(mod_root, xml_rel, DEFAULT_ACTIVE_LAYERS)
    print(f"      Batches: {len(placed_batches)}, unique props: {len(prop_list)}, "
          f"scripts: {len(scene_json['scripts'])}, lights: {len(scene_json['lights'])}, "
          f"joints: {len(scene_json['joints'])}, bodies: {len(scene_json['bodies'])}")

    print("[2/4] Building 256-entry Voxel Plaza palette...")
    entries, pid_to_pal = build_palette_256(prop_list, placed_batches)
    write_materials_custom(str(out_dir / "materials.bin"), entries)

    print("[3/4] Bucketing voxels into 256^3 regions...")
    all_pts = np.vstack([b[0] for b in placed_batches])
    all_pal = np.concatenate([pid_to_pal[b[1]] for b in placed_batches])
    del placed_batches

    # Drop hidden underground script props (e.g. thunder.vox at y=-201.5m)
    keep = (all_pts[:, 1] >= -15.0) & (all_pts[:, 1] <= 120.0)
    if not keep.all():
        all_pts = all_pts[keep]
        all_pal = all_pal[keep]
    ix = np.floor(all_pts[:, 0] / VOXEL + 1e-4).astype(np.int32)
    iy = np.floor(all_pts[:, 1] / VOXEL + 1e-4).astype(np.int32)
    iz = np.floor(all_pts[:, 2] / VOXEL + 1e-4).astype(np.int32)
    del all_pts

    mn_m = (float(ix.min() * VOXEL), float(iy.min() * VOXEL), float(iz.min() * VOXEL))
    mx_m = (float(ix.max() * VOXEL), float(iy.max() * VOXEL), float(iz.max() * VOXEL))
    print(f"      World bounds (m): X=[{mn_m[0]:.1f}, {mx_m[0]:.1f}], Y=[{mn_m[1]:.1f}, {mx_m[1]:.1f}], Z=[{mn_m[2]:.1f}, {mx_m[2]:.1f}], raw voxels={len(ix):,}")

    rx = np.floor_divide(ix, REGION_VOX)
    rz = np.floor_divide(iz, REGION_VOX)
    # Sort by (rz, rx) to group cleanly
    rkey = rz.astype(np.int64) * 100000 + rx.astype(np.int64)
    order = np.argsort(rkey, kind="mergesort")
    ix, iy, iz, all_pal, rx, rz, rkey = ix[order], iy[order], iz[order], all_pal[order], rx[order], rz[order], rkey[order]
    splits = np.flatnonzero(rkey[1:] != rkey[:-1]) + 1
    starts = np.concatenate(([0], splits))
    ends = np.concatenate((splits, [len(rkey)]))

    print(f"[4/4] Packing {len(starts)} regions into voxels.pak...")
    pak = voxio.PakWriter(str(out_dir / "voxels.pak"))
    tot_chunks = tot_solid = 0
    for s, e in zip(starts, ends):
        crx = int(rx[s])
        crz = int(rz[s])
        x0, z0 = crx * REGION_VOX, crz * REGION_VOX
        lix = ix[s:e] - x0
        liy = iy[s:e]
        liz = iz[s:e] - z0
        lpal = all_pal[s:e]

        ymin, ymax = int(liy.min()), int(liy.max()) + 1
        cy0 = voxio.floordiv(ymin, CHUNK)
        cy1 = voxio.floordiv(ymax - 1, CHUNK) + 1
        y0 = cy0 * CHUNK
        ny = (cy1 - cy0) * CHUNK
        arr = np.zeros((ny, REGION_VOX, REGION_VOX), dtype=np.uint8)
        arr[liy - y0, liz, lix] = lpal

        ncy = cy1 - cy0
        occ = arr.reshape(ncy, CHUNK, REGION_CHUNKS, CHUNK, REGION_CHUNKS, CHUNK).any(axis=(1, 3, 5))
        table, data = [], []
        checksum = solid_total = 0
        for (ky, kz, kx) in zip(*np.nonzero(occ)):
            ch = arr[ky * CHUNK:(ky + 1) * CHUNK, kz * CHUNK:(kz + 1) * CHUNK, kx * CHUNK:(kx + 1) * CHUNK]
            flat = np.ascontiguousarray(ch).ravel()
            cx, cy, cz = crx * REGION_CHUNKS + int(kx), cy0 + int(ky), crz * REGION_CHUNKS + int(kz)
            solid = int(np.count_nonzero(flat))
            if flat.min() == flat.max():
                payload = bytes([int(flat[0])])
                flags = 1
            else:
                payload = voxio.rle_encode(flat)
                flags = 0
            h = voxio.chunk_hash(flat)
            checksum = (checksum + (h ^ voxio.chunk_key(cx, cy, cz))) & voxio.M64
            table.append((cx, cy, cz, flags, len(payload), solid))
            data.append(payload)
            solid_total += solid

        hdr_size = 28
        tab_size = len(table) * 20
        blob = bytearray()
        blob += b"RGN1"
        blob += struct.pack("<iiIIQ", crx, crz, len(table), solid_total, checksum)
        off = hdr_size + tab_size
        for (cx, cy, cz, flags, size, solid) in table:
            blob += struct.pack("<hhhHIII", cx, cy, cz, flags, off, size, solid)
            off += size
        for d in data:
            blob += d
        comp = zlib.compress(bytes(blob), 6)
        pak.add(crx, crz, (comp, len(blob)), len(table), solid_total)
        tot_chunks += len(table)
        tot_solid += solid_total

    pak.close()

    # Flat terrain below plaza at y=-1.6m (underwater/sub-plaza base)
    hm = C.CustomHeightmap(size_m=512.0, spacing=4.0, sea_level=-1.6, default_surf=C.SURF_ASPHALT)
    hm.h.fill(-1.8)
    hm.write(str(out_dir / "terrain.bin"))

    # Minimal empty roads/buildings/props/scatter/poi
    lay = C.MapLayout()
    voxio.write_roads(str(out_dir / "roads.bin"), lay)
    voxio.write_buildings(str(out_dir / "buildings.bin"), [], [], [])
    voxio.write_props(str(out_dir / "props.bin"), [], [])
    voxio.write_scatter(str(out_dir / "scatter.bin"), [])
    voxio.write_pois(str(out_dir / "poi.bin"), [], [])

    with open(out_dir / "world.manifest", "wb") as f:
        f.write(b"ACWM")
        f.write(struct.pack("<IIfIIfIIIQQII", 1, 1337, VOXEL, CHUNK, REGION_CHUNKS,
                            hm.SEA_LEVEL, 0, len(pak.index), tot_chunks, tot_solid, 0, 0, 0))
        f.write(b"teardown_import".ljust(32, b"\0"))

    C.render_preview_ppm(hm, lay, str(out_dir / "preview.ppm"), size=192, has_water=False)

    sp = scene_json["spawnpoint"]["pos"]
    map_meta = {
        "schema_version": 1,
        "id": "voxel_plaza",
        "display_name": "Voxel Plaza (Teardown)",
        "description": "Full 10cm voxel conversion of Voxel Plaza v1.9",
        "size_meters": 512.0,
        "difficulty": "Medium",
        "generator": "teardown_import",
        "seed": 1337,
        "voxel_size": VOXEL,
        "has_water": False,
        "sea_level": -1.6,
        "time_of_day": 13.5,
        "spawn_pos": [float(sp[0]), float(sp[1]) + 2.0, float(sp[2])],
        "spawn_heading": 90.0,
        "preview_image": "preview.ppm",
        "bounds_min": list(mn_m),
        "bounds_max": list(mx_m),
        "total_solid_voxels": int(tot_solid),
        "total_regions": len(pak.index),
    }
    with open(out_dir / "map.json", "w") as f:
        json.dump(map_meta, f, indent=2)
    with open(out_dir / "scene.json", "w") as f:
        json.dump(scene_json, f, indent=2)

    print(f"DONE in {time.time() - t0:.2f}s: {tot_solid:,} solid voxels, {tot_chunks:,} chunks, {len(pak.index)} regions -> {out_dir}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--mod", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--xml", default="level.xml")
    args = ap.parse_args()
    write_voxel_plaza(Path(args.mod), Path(args.out), args.xml)
