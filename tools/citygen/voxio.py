"""Voxel rasterization and binary file writers. Format: docs/WORLD_FORMAT.md.

World voxel grid: voxel (ix, iy, iz) covers [ix*0.25, (ix+1)*0.25) metres, etc.
Chunks are 32^3 voxels (8 m). Regions are 8 x 8 chunk columns (64 m x 64 m),
all heights. Each region is rasterized independently (in parallel) from the
building ops that touch it, then split into chunks and run-length encoded.
"""

import math
import struct
import zlib

import numpy as np

VOXEL = 0.125
CHUNK = 32
REGION_CHUNKS = 8
REGION_VOX = CHUNK * REGION_CHUNKS        # 256 voxels = 32 m at 12.5 cm
M64 = (1 << 64) - 1

# chunk hash weights: w[i] = (i * 2654435761 + 97531) mod 2^32, i = linear index (y, z, x order)
_W = ((np.arange(CHUNK ** 3, dtype=np.uint64) * np.uint64(2654435761) + np.uint64(97531))
      & np.uint64(0xFFFFFFFF))

RLE_DT = np.dtype([("v", "u1"), ("n", "<u2")])


def rle_encode(flat):
    """Runs of (value u8, length u16), lengths 1..65535 (long runs are split)."""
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
                rv.append(v)
                rl.append(65535)
                l -= 65535
            rv.append(v)
            rl.append(l)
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


def floordiv(a, b):
    return a // b if a >= 0 else -((-a + b - 1) // b)


# --------------------------------------------------------------- worker side --
_SPECS = None
_CACHE = {}
_CACHE_ORDER = []


def worker_init(specs):
    global _SPECS
    _SPECS = specs


def building_world_ops(b):
    """Cached building ops translated to world voxel coordinates."""
    if b.id in _CACHE:
        return _CACHE[b.id]
    import buildings as B
    ops, lod, floors, top = B.build(b)
    o = ops.copy()
    org = building_origin(b)
    o[:, 0] += org[0]
    o[:, 3] += org[0]
    o[:, 1] += org[1]
    o[:, 4] += org[1]
    o[:, 2] += org[2]
    o[:, 5] += org[2]
    _CACHE[b.id] = o
    _CACHE_ORDER.append(b.id)
    if len(_CACHE_ORDER) > 160:
        _CACHE.pop(_CACHE_ORDER.pop(0), None)
    return o


def building_origin(b):
    return (int(round(b.x0 / VOXEL)), int(round(b.found_y / VOXEL)), int(round(b.z0 / VOXEL)))


def rasterize_region(job):
    """job = (rx, rz, [building indices]). Returns (rx, rz, blob bytes, stats)."""
    rx, rz, bidx = job
    x0, z0 = rx * REGION_VOX, rz * REGION_VOX
    x1, z1 = x0 + REGION_VOX, z0 + REGION_VOX
    clipped = []
    ymin, ymax = 1 << 30, -(1 << 30)
    for i in bidx:
        o = building_world_ops(_SPECS[i])
        c = o.copy()
        c[:, 0] = np.maximum(c[:, 0], x0)
        c[:, 3] = np.minimum(c[:, 3], x1)
        c[:, 2] = np.maximum(c[:, 2], z0)
        c[:, 5] = np.minimum(c[:, 5], z1)
        keep = (c[:, 3] > c[:, 0]) & (c[:, 5] > c[:, 2]) & (c[:, 4] > c[:, 1])
        c = c[keep]
        if len(c):
            clipped.append(c)
            ymin = min(ymin, int(c[:, 1].min()))
            ymax = max(ymax, int(c[:, 4].max()))
    if not clipped:
        return rx, rz, None, (0, 0, 0)
    cy0 = floordiv(ymin, CHUNK)
    cy1 = floordiv(ymax - 1, CHUNK) + 1
    y0 = cy0 * CHUNK
    ny = (cy1 - cy0) * CHUNK
    arr = np.zeros((ny, REGION_VOX, REGION_VOX), dtype=np.uint8)
    for c in clipped:
        c[:, 0] -= x0
        c[:, 3] -= x0
        c[:, 2] -= z0
        c[:, 5] -= z0
        c[:, 1] -= y0
        c[:, 4] -= y0
        for (a0, b0, c0, a1, b1, c1, v) in c.tolist():
            arr[b0:b1, c0:c1, a0:a1] = v
    ncy = cy1 - cy0
    occ = arr.reshape(ncy, CHUNK, REGION_CHUNKS, CHUNK, REGION_CHUNKS, CHUNK).any(axis=(1, 3, 5))
    table = []
    data = []
    off = 0
    checksum = 0
    solid_total = 0
    for (ky, kz, kx) in zip(*np.nonzero(occ)):
        ch = arr[ky * CHUNK:(ky + 1) * CHUNK, kz * CHUNK:(kz + 1) * CHUNK, kx * CHUNK:(kx + 1) * CHUNK]
        flat = np.ascontiguousarray(ch).ravel()
        cx, cy, cz = rx * REGION_CHUNKS + int(kx), cy0 + int(ky), rz * REGION_CHUNKS + int(kz)
        solid = int(np.count_nonzero(flat))
        if flat.min() == flat.max():
            payload = bytes([int(flat[0])])
            flags = 1
        else:
            payload = rle_encode(flat)
            flags = 0
        h = chunk_hash(flat)
        checksum = (checksum + (h ^ chunk_key(cx, cy, cz))) & M64
        table.append((cx, cy, cz, flags, len(payload), solid))
        data.append(payload)
        solid_total += solid
    hdr_size = 4 + 4 + 4 + 4 + 4 + 8
    tab_size = len(table) * 20
    blob = bytearray()
    blob += b"RGN1"
    blob += struct.pack("<iiIIQ", rx, rz, len(table), solid_total, checksum)
    off = hdr_size + tab_size
    for (cx, cy, cz, flags, size, solid) in table:
        blob += struct.pack("<hhhHIII", cx, cy, cz, flags, off, size, solid)
        off += size
    for d in data:
        blob += d
    comp = zlib.compress(bytes(blob), 6)
    return rx, rz, (comp, len(blob)), (len(table), solid_total, len(comp))


# --------------------------------------------------------------- writers --
class PakWriter:
    def __init__(self, path):
        self.f = open(path, "wb")
        self.index = []
        self.f.write(b"\0" * 40)   # header placeholder

    def add(self, rx, rz, blob, nchunks, solid):
        """blob is the zlib-compressed RGN1 region (see rasterize_region)."""
        comp, raw_size = blob
        off = self.f.tell()
        self.f.write(comp)
        self.index.append((rx, rz, off, len(comp), raw_size, nchunks, solid))

    def close(self):
        self.index.sort(key=lambda e: (e[1], e[0]))
        idx_off = self.f.tell()
        for (rx, rz, off, csize, rsize, n, solid) in self.index:
            self.f.write(struct.pack("<iiQIIII", rx, rz, off, csize, rsize, n, solid))
        self.f.seek(0)
        self.f.write(b"ACVP")
        # version 2: region blobs are zlib streams (compression = 1)
        self.f.write(struct.pack("<IfIIIQI", 2, VOXEL, CHUNK, REGION_CHUNKS, len(self.index), idx_off, 1))
        self.f.write(b"\0" * 4)
        self.f.close()


def write_buildings(path, specs, lods, extra):
    """extra[i] = (floors, top_vox, aabb(6 ints world voxels), facade_pal, glass_pal)."""
    import buildings as B
    front_code = {"-z": 0, "+z": 1, "-x": 2, "+x": 3}
    with open(path, "wb") as f:
        nlod = sum(len(l) for l in lods)
        f.write(b"ACBL")
        f.write(struct.pack("<III", 1, len(specs), nlod))
        first = 0
        for b, lod, ex in zip(specs, lods, extra):
            floors, top, aabb = ex
            ox, oy, oz = building_origin(b)
            f.write(struct.pack("<IBBBB3i6i7fIHH", b.id, B.KIND_CODE[b.kind], b.zone, front_code[b.front],
                                min(255, floors), ox, oy, oz, *aabb,
                                b.x0, b.z0, b.x1, b.z1, b.base_y, b.found_y, (oy + top) * VOXEL,
                                first, len(lod), 0))
            first += len(lod)
        for b, lod in zip(specs, lods):
            ox, oy, oz = building_origin(b)
            for (u0, y0, v0, u1, y1, v1, pal, glass) in lod:
                f.write(struct.pack("<6fBBH", (ox + u0) * VOXEL, (oy + y0) * VOXEL, (oz + v0) * VOXEL,
                                    (ox + u1) * VOXEL, (oy + y1) * VOXEL, (oz + v1) * VOXEL, pal, glass, b.id & 0xFFFF))


def write_roads(path, lay):
    with open(path, "wb") as f:
        npts = sum(len(r.pts) for r in lay.roads)
        f.write(b"ACRD")
        f.write(struct.pack("<IIIII", 1, len(lay.roads), npts, len(lay.intersections), len(lay.pads)))
        first = 0
        for r in lay.roads:
            f.write(struct.pack("<IBBHffII", r.id, r.kind, 0 if r.axis == "x" else 1, 0, r.width, r.sidewalk,
                                first, len(r.pts)))
            first += len(r.pts)
        for r in lay.roads:
            for (x, y, z, br) in r.pts:
                f.write(struct.pack("<fffI", x, y, z, 1 if br else 0))
        for (x, y, z, sx, sz, ra, rb) in lay.intersections:
            f.write(struct.pack("<fffffII", x, y, z, sx, sz, ra, rb))
        pad_code = {"apron": 0, "helipad": 1, "runway_shoulder": 2, "plaza": 3}
        for (kind, x0, z0, x1, z1, y) in lay.pads:
            f.write(struct.pack("<B3x5f", pad_code[kind], x0, z0, x1, z1, y))


def write_props(path, templates, instances):
    with open(path, "wb") as f:
        f.write(b"ACPR")
        f.write(struct.pack("<III", 1, len(templates), len(instances)))
        for t in templates:
            a2 = np.repeat(np.repeat(np.repeat(t.a, 2, axis=0), 2, axis=1), 2, axis=2)
            sy, sz, sx = a2.shape
            rle = rle_encode(a2.ravel())
            nb = t.name.encode("ascii")[:31]
            f.write(struct.pack("<32sfHHHHffII", nb, t.vsize * 0.5, sx, sy, sz, t.flags, t.pivot[0] * 2.0, t.pivot[1] * 2.0,
                                int(np.count_nonzero(a2)), len(rle)))
            f.write(rle)
        for (tid, flags, x, y, z, yaw, seed) in instances:
            f.write(struct.pack("<HHffffI", tid, flags, x, y, z, yaw, seed))


def write_scatter(path, scatter):
    with open(path, "wb") as f:
        f.write(b"ACSC")
        f.write(struct.pack("<II", 1, len(scatter)))
        for (t, x, y, z, yaw, s) in scatter:
            f.write(struct.pack("<B3x5f", t, x, y, z, yaw, s))


def write_pois(path, pois, sites):
    with open(path, "wb") as f:
        f.write(b"ACPO")
        f.write(struct.pack("<III", 1, len(pois), len(sites)))
        for (name, x, y, z, yaw) in pois:
            f.write(struct.pack("<32s4f", name.encode("ascii")[:31], x, y, z, yaw))
        for (zone, bid, x, y, z) in sites:
            f.write(struct.pack("<B3xI3f", zone, bid, x, y, z))
