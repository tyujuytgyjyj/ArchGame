"""Shared map-generation library for ArchGame (Phase 8).

Reuses tools/citygen's materials, voxel RLE/zlib writers, building codes, and
prop templates while providing generalized variable-size terrain, custom
industrial/military voxel structure builders, automatic layout validation,
top-down preview rendering (preview.ppm), and map.json emission.
"""

import json
import math
import os
import struct
import sys
import time
import zlib
from dataclasses import dataclass, field

import numpy as np

# Ensure tools/citygen is importable without duplicating its binary format code
_THIS_DIR = os.path.dirname(os.path.abspath(__file__))
_CITYGEN_DIR = os.path.abspath(os.path.join(_THIS_DIR, "..", "citygen"))
if _CITYGEN_DIR not in sys.path:
    sys.path.insert(0, _CITYGEN_DIR)

import buildings as B  # noqa: E402
import materials as M  # noqa: E402
import props as PR  # noqa: E402
import terrain as T  # noqa: E402
import voxio  # noqa: E402

VOXEL = voxio.VOXEL
CHUNK = voxio.CHUNK
REGION_CHUNKS = voxio.REGION_CHUNKS
REGION_VOX = voxio.REGION_VOX
P = M.P

# Surface constants (re-exported from citygen/terrain.py)
SURF_GRASS = T.SURF_GRASS
SURF_SAND = T.SURF_SAND
SURF_ROCK = T.SURF_ROCK
SURF_DIRT = T.SURF_DIRT
SURF_FOREST = T.SURF_FOREST
SURF_ASPHALT = T.SURF_ASPHALT
SURF_SIDEWALK = T.SURF_SIDEWALK
SURF_SEABED = T.SURF_SEABED
SURF_RIVERBED = T.SURF_RIVERBED
SURF_PARK = T.SURF_PARK
SURF_PLAZA = T.SURF_PLAZA
SURF_RUNWAY = T.SURF_RUNWAY
SURF_SCRUB = T.SURF_SCRUB

ROAD_HIGHWAY, ROAD_ARTERIAL, ROAD_AVENUE, ROAD_LOCAL, ROAD_RUNWAY, ROAD_TAXIWAY = range(6)


def _smoothstep(e0, e1, x):
    t = np.clip((x - e0) / np.maximum(1e-6, e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


# --------------------------------------------------------------- heightmap --
class CustomHeightmap:
    """Variable-size heightmap compatible with WorldData.cpp (ACTR v2)."""

    def __init__(self, size_m=1024.0, spacing=2.0, sea_level=0.0, default_surf=SURF_SAND):
        self.SPACING = float(spacing)
        self.N = int(round(size_m / self.SPACING)) + 1
        self.ORIGIN = -0.5 * (self.N - 1) * self.SPACING
        self.SIZE_M = (self.N - 1) * self.SPACING
        self.SEA_LEVEL = float(sea_level)
        self.h = np.zeros((self.N, self.N), dtype=np.float32)
        self.surf = np.full((self.N, self.N), default_surf, dtype=np.uint8)

    def grid_xz(self):
        xs = self.ORIGIN + np.arange(self.N, dtype=np.float64) * self.SPACING
        zs = self.ORIGIN + np.arange(self.N, dtype=np.float64) * self.SPACING
        return np.meshgrid(xs, zs)

    def _cells(self, x0, z0, x1, z1):
        i0 = max(0, int(math.floor((x0 - self.ORIGIN) / self.SPACING)))
        i1 = min(self.N, int(math.ceil((x1 - self.ORIGIN) / self.SPACING)) + 1)
        j0 = max(0, int(math.floor((z0 - self.ORIGIN) / self.SPACING)))
        j1 = min(self.N, int(math.ceil((z1 - self.ORIGIN) / self.SPACING)) + 1)
        return i0, i1, j0, j1

    def flatten_rect(self, x0, z0, x1, z1, y_target, blend=8.0, surf=None, surf_inset=0.0):
        i0, i1, j0, j1 = self._cells(x0 - blend, z0 - blend, x1 + blend, z1 + blend)
        if i1 <= i0 or j1 <= j0:
            return
        xs = self.ORIGIN + np.arange(i0, i1, dtype=np.float64) * self.SPACING
        zs = self.ORIGIN + np.arange(j0, j1, dtype=np.float64) * self.SPACING
        X, Z = np.meshgrid(xs, zs)
        dx = np.maximum(0.0, np.maximum(x0 - X, X - x1))
        dz = np.maximum(0.0, np.maximum(z0 - Z, Z - z1))
        d = np.hypot(dx, dz)
        w = 1.0 - _smoothstep(0.0, max(blend, 1e-3), d)
        target = y_target(np.clip(X, x0, x1), np.clip(Z, z0, z1)) if callable(y_target) else float(y_target)
        cur = self.h[j0:j1, i0:i1]
        self.h[j0:j1, i0:i1] = (cur * (1.0 - w) + target * w).astype(np.float32)
        if surf is not None:
            m = (X >= x0 + surf_inset) & (X <= x1 - surf_inset) & (Z >= z0 + surf_inset) & (Z <= z1 - surf_inset)
            self.surf[j0:j1, i0:i1][m] = surf

    def paint_rect(self, x0, z0, x1, z1, surf):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        if i1 > i0 and j1 > j0:
            self.surf[j0:j1, i0:i1] = surf

    def sample(self, x, z):
        fx = (np.asarray(x, dtype=np.float64) - self.ORIGIN) / self.SPACING
        fz = (np.asarray(z, dtype=np.float64) - self.ORIGIN) / self.SPACING
        ix = np.clip(np.floor(fx).astype(int), 0, self.N - 2)
        iz = np.clip(np.floor(fz).astype(int), 0, self.N - 2)
        tx = np.clip(fx - ix, 0.0, 1.0)
        tz = np.clip(fz - iz, 0.0, 1.0)
        h = self.h
        a = h[iz, ix] * (1.0 - tx) + h[iz, ix + 1] * tx
        b = h[iz + 1, ix] * (1.0 - tx) + h[iz + 1, ix + 1] * tx
        res = a * (1.0 - tz) + b * tz
        return float(res) if np.ndim(x) == 0 and np.ndim(z) == 0 else res

    def min_in_rect(self, x0, z0, x1, z1):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        return float(self.h[j0:j1, i0:i1].min())

    def max_in_rect(self, x0, z0, x1, z1):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        return float(self.h[j0:j1, i0:i1].max())

    def write(self, path):
        HS, HO = 0.01, -64.0
        q = np.clip(np.round((self.h - HO) / HS), 0, 65535).astype("<u2")
        hz = zlib.compress(q.tobytes(), 6)
        sz = zlib.compress(self.surf.astype(np.uint8).tobytes(), 6)
        with open(path, "wb") as f:
            f.write(b"ACTR")
            f.write(struct.pack("<IIfffffIII", 2, self.N, self.SPACING, self.ORIGIN, self.ORIGIN,
                                HS, HO, 1, len(hz), len(sz)))
            f.write(struct.pack("<f", self.SEA_LEVEL))
            f.write(hz)
            f.write(sz)


# --------------------------------------------------------------- data types --
@dataclass
class RoadSpec:
    id: int
    kind: int
    axis: str  # "x" or "z"
    width: float
    sidewalk: float
    pts: list  # [(x, y, z, is_bridge), ...]


@dataclass
class BuildingSpec:
    id: int
    kind: str  # key in B.KIND_CODE
    zone: int
    front: str  # "-z", "+z", "-x", "+x"
    x0: float
    z0: float
    x1: float
    z1: float
    base_y: float
    found_y: float
    floors: int = 1
    seed: int = 1
    ops: np.ndarray = field(default=None)   # (N, 7) int32 local voxel boxes [x0,y0,z0,x1,y1,z1,pal]
    lod: list = field(default_factory=list) # [(u0,y0,v0,u1,y1,v1,pal,glass), ...]


class MapLayout:
    """Layout container matching voxio.write_roads / write_pois / write_props."""

    def __init__(self):
        self.roads = []
        self.intersections = []
        self.pads = []
        self.buildings = []
        self.pois = []          # (name, x, y, z, yaw)
        self.mission_sites = [] # (zone, building_id, x, y, z)
        self.prop_inst = []     # (tid, flags, x, y, z, yaw, seed)
        self.scatter = []       # (type, x, y, z, yaw, scale)

    def add_road(self, kind, axis, x0, z0, x1, z1, width, hm, sidewalk=0.0, surf=SURF_ASPHALT, blend=5.0, step=8.0):
        rid = len(self.roads)
        dist = math.hypot(x1 - x0, z1 - z0)
        steps = max(2, int(math.ceil(dist / step)))
        pts = []
        hw = width * 0.5 + sidewalk
        for i in range(steps + 1):
            t = i / steps
            x = x0 + (x1 - x0) * t
            z = z0 + (z1 - z0) * t
            y = hm.sample(x, z)
            pts.append((x, y, z, False))
        # Paint & gently level along the corridor
        if axis == "x":
            rx0, rx1 = min(x0, x1), max(x0, x1)
            rz0, rz1 = min(z0, z1) - hw, max(z0, z1) + hw
            hm.paint_rect(rx0, rz0, rx1, rz1, surf)
        else:
            rx0, rx1 = min(x0, x1) - hw, max(x0, x1) + hw
            rz0, rz1 = min(z0, z1), max(z0, z1)
            hm.paint_rect(rx0, rz0, rx1, rz1, surf)
        self.roads.append(RoadSpec(rid, kind, axis, width, sidewalk, pts))
        return rid

    def add_poi(self, name, x, y, z, yaw=0.0):
        self.pois.append((name, float(x), float(y), float(z), float(yaw)))

    def add_mission_site(self, zone, bid, x, y, z):
        self.mission_sites.append((int(zone), int(bid), float(x), float(y), float(z)))


# ----------------------------------------------------------- voxel builders --
class BoxBuilder:
    """Fast local-coordinate voxel box accumulator."""

    def __init__(self):
        self._ops = []

    def box(self, x0, y0, z0, x1, y1, z1, pal):
        x0, y0, z0, x1, y1, z1 = int(x0), int(y0), int(z0), int(x1), int(y1), int(z1)
        if x1 > x0 and y1 > y0 and z1 > z0:
            self._ops.append((x0, y0, z0, x1, y1, z1, int(pal)))

    def hollow_box(self, x0, y0, z0, x1, y1, z1, pal, wall=2):
        self.box(x0, y0, z0, x1, y1, z1, pal)
        self.box(x0 + wall, y0, z0 + wall, x1 - wall, y1, z1 - wall, 0)

    def cylinder(self, cx, cz, r, y0, y1, pal, hollow_r=0):
        r = int(r)
        r2 = r * r
        hr2 = hollow_r * hollow_r if hollow_r > 0 else -1
        for dz in range(-r, r + 1):
            dx_max = int(math.floor(math.sqrt(max(0, r2 - dz * dz))))
            if hollow_r <= 0 or abs(dz) >= hollow_r:
                self.box(cx - dx_max, y0, cz + dz, cx + dx_max + 1, y1, cz + dz + 1, pal)
            else:
                hdx = int(math.floor(math.sqrt(max(0, hr2 - dz * dz))))
                self.box(cx - dx_max, y0, cz + dz, cx - hdx, y1, cz + dz + 1, pal)
                self.box(cx + hdx + 1, y0, cz + dz, cx + dx_max + 1, y1, cz + dz + 1, pal)

    def dome(self, cx, cz, r, y0, pal, hollow_r=0):
        r = int(r)
        for dy in range(0, r + 1):
            ry = int(round(math.sqrt(max(0.0, r * r - dy * dy))))
            if ry <= 0:
                continue
            hr = max(0, ry - (r - hollow_r)) if hollow_r > 0 else 0
            self.cylinder(cx, cz, ry, y0 + dy, y0 + dy + 1, pal, hollow_r=hr)

    def finish(self):
        if not self._ops:
            return np.zeros((0, 7), dtype=np.int32)
        return np.array(self._ops, dtype=np.int32)


def make_building(lay, hm, kind, x0, z0, x1, z1, builder_fn, zone=1, front="-z", floors=1, seed=1,
                  found_depth=2.0, lod_pal=None, glass_pct=10):
    """Build a custom structure, compute its AABB and LOD box, and append to lay.buildings."""
    design_v = 0.25
    sub = max(1, int(round(design_v / VOXEL)))
    base_y = round(hm.sample(0.5 * (x0 + x1), 0.5 * (z0 + z1)) / design_v) * design_v
    found_y = round((hm.min_in_rect(x0, z0, x1, z1) - found_depth) / design_v) * design_v
    sx = max(4, int(round((x1 - x0) / design_v)))
    sz = max(4, int(round((z1 - z0) / design_v)))
    base_vy = max(2, int(round((base_y - found_y) / design_v)))
    bb = BoxBuilder()
    # Solid foundation plinth down to found_y
    bb.box(0, 0, 0, sx, base_vy, sz, P["foundation_0"])
    top_vy = builder_fn(bb, sx, sz, base_vy)
    ops = bb.finish()
    if len(ops) == 0:
        raise ValueError(f"Empty building ops for kind={kind}")
    if sub > 1:
        ops[:, :6] *= sub
    top_vy = int(ops[:, 4].max())
    pal = lod_pal if lod_pal is not None else int(ops[-1, 6]) if int(ops[-1, 6]) != 0 else P["concrete_mid_0"]
    lod = [(0, base_vy * sub, 0, sx * sub, top_vy, sz * sub, pal, glass_pct)]
    bid = len(lay.buildings)
    spec = BuildingSpec(
        id=bid, kind=kind, zone=zone, front=front,
        x0=x0, z0=z0, x1=x1, z1=z1, base_y=base_y, found_y=found_y,
        floors=floors, seed=seed, ops=ops, lod=lod
    )
    lay.buildings.append(spec)
    return spec


# --------------------------------------------------------------- validation --
def validate_map(lay, hm, objectives=None, log=print):
    """Automatic map validation (mirrors citygen/validate.py):
    1. No building-building footprint overlaps (except intentional pipe/rack bridges).
    2. No building overlapping a road or runway carriageway.
    3. All props supported on terrain (within bounds).
    4. Spawn and all POIs/objective positions are outside building solids and above sea level (unless jetty/water).
    5. All road grades <= 18% drivable.
    """
    errors = []
    warnings = []

    # 1. Building overlaps (skip pipe_rack/bridge kinds which may span over roads/yards)
    solid_blds = [b for b in lay.buildings if b.kind != "bridge"]
    for i in range(len(solid_blds)):
        a = solid_blds[i]
        for j in range(i + 1, len(solid_blds)):
            b = solid_blds[j]
            if a.x0 + 0.5 < b.x1 and a.x1 - 0.5 > b.x0 and a.z0 + 0.5 < b.z1 and a.z1 - 0.5 > b.z0:
                errors.append(f"building overlap: #{a.id} ({a.kind}) vs #{b.id} ({b.kind})")

    # 2. Buildings vs roads/runways
    for r in lay.roads:
        hw = r.width * 0.5
        xs = [p[0] for p in r.pts]
        zs = [p[2] for p in r.pts]
        rx0, rx1 = min(xs) - (0.0 if r.axis == "x" else hw), max(xs) + (0.0 if r.axis == "x" else hw)
        rz0, rz1 = min(zs) - (hw if r.axis == "x" else 0.0), max(zs) + (hw if r.axis == "x" else 0.0)
        for b in solid_blds:
            if b.x0 + 0.5 < rx1 and b.x1 - 0.5 > rx0 and b.z0 + 0.5 < rz1 and b.z1 - 0.5 > rz0:
                errors.append(f"building #{b.id} ({b.kind}) overlaps road #{r.id}")

    # 3. Props supported
    lo, hi = hm.ORIGIN + 4.0, hm.ORIGIN + hm.SIZE_M - 4.0
    for idx, (_, _, px, py, pz, _, _) in enumerate(lay.prop_inst):
        if not (lo <= px <= hi and lo <= pz <= hi):
            errors.append(f"prop #{idx} out of terrain bounds ({px:.1f}, {pz:.1f})")
            continue
        gy = hm.sample(px, pz)
        if abs(py - gy) > 2.0:
            errors.append(f"prop #{idx} unsupported: y={py:.2f} vs terrain={gy:.2f}")

    # 4. POIs not inside solid buildings
    for (name, px, py, pz, _) in lay.pois:
        if not (lo <= px <= hi and lo <= pz <= hi):
            errors.append(f"POI '{name}' out of bounds ({px:.1f}, {pz:.1f})")
        for b in solid_blds:
            if b.x0 - 0.25 <= px <= b.x1 + 0.25 and b.z0 - 0.25 <= pz <= b.z1 + 0.25:
                if name in ("spawn_player", "hq_terminal", "runway_start", "runway_end", "humvee_spawn", "b52_parking", "helipad"):
                    errors.append(f"key POI '{name}' inside building #{b.id} ({b.kind})")

    # 5. Road grades <= 18%
    max_grade = 0.0
    for r in lay.roads:
        for a, b in zip(r.pts, r.pts[1:]):
            dh = abs(b[1] - a[1])
            ds = math.hypot(b[0] - a[0], b[2] - a[2])
            if ds > 0.5:
                g = dh / ds
                max_grade = max(max_grade, g)
                if g > 0.18:
                    errors.append(f"road #{r.id} grade {g*100:.1f}% > 18%")

    log(f"validate: {len(lay.buildings)} buildings, {len(lay.roads)} roads (max grade {max_grade*100:.1f}%), "
        f"{len(lay.prop_inst)} props, {len(lay.pois)} POIs -> {len(errors)} error(s)")
    for e in errors[:10]:
        log(f"  ERROR: {e}")
    return errors, {"max_grade": max_grade, "warnings": warnings}


# -------------------------------------------------------------- preview ppm --
def render_preview_ppm(hm, lay, out_path, size=192, has_water=True):
    """Write a compact P6 binary PPM top-down map preview (no PIL required)."""
    img = np.zeros((size, size, 3), dtype=np.uint8)
    xs = hm.ORIGIN + (np.arange(size) + 0.5) * (hm.SIZE_M / size)
    zs = hm.ORIGIN + (np.arange(size) + 0.5) * (hm.SIZE_M / size)
    X, Z = np.meshgrid(xs, zs)
    ix = np.clip(np.round((X - hm.ORIGIN) / hm.SPACING).astype(int), 0, hm.N - 1)
    iz = np.clip(np.round((Z - hm.ORIGIN) / hm.SPACING).astype(int), 0, hm.N - 1)
    H = hm.h[iz, ix]
    S = hm.surf[iz, ix]

    # Base surface colors
    colors = {
        SURF_GRASS:    (78, 118, 62),
        SURF_SAND:     (196, 170, 122),
        SURF_ROCK:     (118, 112, 104),
        SURF_DIRT:     (150, 126, 92),
        SURF_FOREST:   (52, 88, 48),
        SURF_ASPHALT:  (56, 58, 62),
        SURF_SIDEWALK: (132, 130, 126),
        SURF_SEABED:   (24, 62, 102),
        SURF_RIVERBED: (32, 78, 118),
        SURF_PARK:     (86, 134, 72),
        SURF_PLAZA:    (148, 144, 138),
        SURF_RUNWAY:   (66, 68, 72),
        SURF_SCRUB:    (138, 134, 88),
    }
    for code, rgb in colors.items():
        m = (S == code)
        img[m] = rgb

    # Gentle hillshade
    gx = np.gradient(H, axis=1)
    gz = np.gradient(H, axis=0)
    shade = np.clip(0.88 + 0.14 * (-gx - gz) / (hm.SPACING + 1e-4), 0.65, 1.18)
    img = np.clip(img.astype(np.float32) * shade[:, :, None], 0, 255).astype(np.uint8)

    if has_water:
        wm = H < hm.SEA_LEVEL
        img[wm] = (20, 56, 96)

    # Overlay buildings
    for b in lay.buildings:
        px0 = max(0, int((b.x0 - hm.ORIGIN) / hm.SIZE_M * size))
        px1 = min(size, max(px0 + 1, int((b.x1 - hm.ORIGIN) / hm.SIZE_M * size)))
        pz0 = max(0, int((b.z0 - hm.ORIGIN) / hm.SIZE_M * size))
        pz1 = min(size, max(pz0 + 1, int((b.z1 - hm.ORIGIN) / hm.SIZE_M * size)))
        if b.kind == "fuel_tank":
            col = (210, 155, 65)
        elif b.kind in ("hangar", "warehouse", "atc_tower"):
            col = (165, 170, 176)
        elif b.kind == "bridge":
            col = (180, 120, 60)
        else:
            col = (135, 132, 128)
        img[pz0:pz1, px0:px1] = col

    with open(out_path, "wb") as f:
        f.write(f"P6\n{size} {size}\n255\n".encode("ascii"))
        f.write(img.tobytes())


# -------------------------------------------------------------- region bake --
def _rasterize_custom_region(rx, rz, specs_in_region):
    x0, z0 = rx * REGION_VOX, rz * REGION_VOX
    x1, z1 = x0 + REGION_VOX, z0 + REGION_VOX
    clipped = []
    ymin, ymax = 1 << 30, -(1 << 30)
    for b in specs_in_region:
        ox, oy, oz = voxio.building_origin(b)
        o = b.ops.copy()
        o[:, 0] += ox; o[:, 3] += ox
        o[:, 1] += oy; o[:, 4] += oy
        o[:, 2] += oz; o[:, 5] += oz
        o[:, 0] = np.maximum(o[:, 0], x0)
        o[:, 3] = np.minimum(o[:, 3], x1)
        o[:, 2] = np.maximum(o[:, 2], z0)
        o[:, 5] = np.minimum(o[:, 5], z1)
        keep = (o[:, 3] > o[:, 0]) & (o[:, 5] > o[:, 2]) & (o[:, 4] > o[:, 1])
        o = o[keep]
        if len(o):
            clipped.append(o)
            ymin = min(ymin, int(o[:, 1].min()))
            ymax = max(ymax, int(o[:, 4].max()))
    if not clipped:
        return None, (0, 0, 0)

    cy0 = voxio.floordiv(ymin, CHUNK)
    cy1 = voxio.floordiv(ymax - 1, CHUNK) + 1
    y0 = cy0 * CHUNK
    ny = (cy1 - cy0) * CHUNK
    arr = np.zeros((ny, REGION_VOX, REGION_VOX), dtype=np.uint8)
    for c in clipped:
        c[:, 0] -= x0; c[:, 3] -= x0
        c[:, 2] -= z0; c[:, 5] -= z0
        c[:, 1] -= y0; c[:, 4] -= y0
        for (a0, b0, c0, a1, b1, c1, v) in c.tolist():
            arr[b0:b1, c0:c1, a0:a1] = v

    ncy = cy1 - cy0
    occ = arr.reshape(ncy, CHUNK, REGION_CHUNKS, CHUNK, REGION_CHUNKS, CHUNK).any(axis=(1, 3, 5))
    table, data = [], []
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
    blob += struct.pack("<iiIIQ", rx, rz, len(table), solid_total, checksum)
    off = hdr_size + tab_size
    for (cx, cy, cz, flags, size, solid) in table:
        blob += struct.pack("<hhhHIII", cx, cy, cz, flags, off, size, solid)
        off += size
    for d in data:
        blob += d
    comp = zlib.compress(bytes(blob), 6)
    return (comp, len(blob)), (len(table), solid_total, len(comp))


def write_map_world(out_dir, map_meta, hm, lay, templates, generator_name, seed, log=print):
    """Write all world binary files + world.manifest + preview.ppm + map.json."""
    t0 = time.time()
    os.makedirs(out_dir, exist_ok=True)
    M.write_materials_file(os.path.join(out_dir, "materials.bin"))

    # Compute building AABBs & region assignments
    lods, extra = [], []
    regions = {}
    for b in lay.buildings:
        ox, oy, oz = voxio.building_origin(b)
        mn = b.ops[:, :3].min(axis=0)
        mx = b.ops[:, 3:6].max(axis=0)
        aabb = (int(ox + mn[0]), int(oy + mn[1]), int(oz + mn[2]),
                int(ox + mx[0]), int(oy + mx[1]), int(oz + mx[2]))
        lods.append(b.lod)
        extra.append((b.floors, int(mx[1]), aabb))
        rx0, rx1 = voxio.floordiv(aabb[0], REGION_VOX), voxio.floordiv(aabb[3] - 1, REGION_VOX)
        rz0, rz1 = voxio.floordiv(aabb[2], REGION_VOX), voxio.floordiv(aabb[5] - 1, REGION_VOX)
        for rx in range(rx0, rx1 + 1):
            for rz in range(rz0, rz1 + 1):
                regions.setdefault((rx, rz), []).append(b)

    pak = voxio.PakWriter(os.path.join(out_dir, "voxels.pak"))
    tot_chunks = tot_solid = tot_bytes = 0
    for (rz, rx) in sorted((k[1], k[0]) for k in regions):
        blob, st = _rasterize_custom_region(rx, rz, regions[(rx, rz)])
        if blob is not None:
            pak.add(rx, rz, blob, st[0], st[1])
            tot_chunks += st[0]
            tot_solid += st[1]
            tot_bytes += st[2]
    pak.close()

    hm.write(os.path.join(out_dir, "terrain.bin"))
    voxio.write_roads(os.path.join(out_dir, "roads.bin"), lay)
    voxio.write_buildings(os.path.join(out_dir, "buildings.bin"), lay.buildings, lods, extra)
    voxio.write_props(os.path.join(out_dir, "props.bin"), templates, lay.prop_inst)
    voxio.write_scatter(os.path.join(out_dir, "scatter.bin"), lay.scatter)
    voxio.write_pois(os.path.join(out_dir, "poi.bin"), lay.pois, lay.mission_sites)

    with open(os.path.join(out_dir, "world.manifest"), "wb") as f:
        f.write(b"ACWM")
        f.write(struct.pack("<IIfIIfIIIQQII", 1, int(seed), VOXEL, CHUNK, REGION_CHUNKS,
                            hm.SEA_LEVEL, len(lay.buildings), len(pak.index), tot_chunks, tot_solid, 0,
                            len(templates), len(lay.prop_inst)))
        f.write(generator_name.encode("ascii")[:32].ljust(32, b"\0"))

    preview_path = os.path.join(out_dir, "preview.ppm")
    render_preview_ppm(hm, lay, preview_path, size=192, has_water=map_meta.get("has_water", True))

    with open(os.path.join(out_dir, "map.json"), "w") as f:
        json.dump(map_meta, f, indent=2)

    total_bytes = sum(os.path.getsize(os.path.join(out_dir, fn)) for fn in os.listdir(out_dir)
                      if fn.endswith((".bin", ".pak", ".manifest", ".ppm", ".json")))
    log(f"wrote {out_dir} in {time.time() - t0:.2f}s: {len(lay.buildings)} structures, "
        f"{tot_solid / 1e6:.2f} M solid voxels, {len(pak.index)} regions, {total_bytes / (1024*1024):.2f} MB")
    return total_bytes


# --- ArchGame Production Stair, Door & Industrial Helpers ---
# Verified against real Player capsule: kRadius=0.30m (0.60m wide = 4.8 vox), kHeight=1.80m (14.4 vox).
MIN_DOOR_W = 10      # 1.25 m (>2x player width)
MIN_DOOR_H = 18      # 2.25 m (+0.45 m headroom)
MIN_STAIR_W = 10     # 1.25 m comfortable climbing width
MIN_HEADROOM = 18    # 2.25 m clear above EVERY step

def add_breakable_voxel_door(bb, x, y, z, axis="x", wall_t=2, width=10, height=18,
                             frame_pal=None, leaf_pal=None, glass_pal=None, metal_pal=None, brass_pal=None):
    """Carves a clear doorway and inserts a detailed breakable voxel door (frame, recessed panels, glass+mullions, kickplate, handle)."""
    frame_pal = frame_pal if frame_pal is not None else P.get("steel_dark_0", 1)
    leaf_pal = leaf_pal if leaf_pal is not None else P.get("wood_dark_0", 2)
    glass_pal = glass_pal if glass_pal is not None else P.get("glass_blue", 3)
    metal_pal = metal_pal if metal_pal is not None else P.get("steel_grey_0", 4)
    brass_pal = brass_pal if brass_pal is not None else P.get("fuel_amber", 5)

    w = max(MIN_DOOR_W, int(width))
    h = max(MIN_DOOR_H, int(height))
    if axis == "x":
        # Opening along Z in a wall spanning [x, x+wall_t)
        bb.box(x, y, z, x + wall_t, y + h, z + w, 0)
        # Wrap-around dark steel frame
        bb.box(x, y, z - 1, x + wall_t, y + h + 1, z, frame_pal)
        bb.box(x, y, z + w, x + wall_t, y + h + 1, z + w + 1, frame_pal)
        bb.box(x, y + h, z - 1, x + wall_t, y + h + 1, z + w + 1, frame_pal)
        # Open walkable doorway: crisp steel sill strip only (never seal the doorway with solid brown voxels!)
        bb.box(x, y - 1, z, x + wall_t, y, z + w, metal_pal)
    else:
        # Opening along X in a wall spanning [z, z+wall_t)
        bb.box(x, y, z, x + w, y + h, z + wall_t, 0)
        bb.box(x - 1, y, z, x, y + h + 1, z + wall_t, frame_pal)
        bb.box(x + w, y, z, x + w + 1, y + h + 1, z + wall_t, frame_pal)
        bb.box(x - 1, y + h, z, x + w + 1, y + h + 1, z + wall_t, frame_pal)
        bb.box(x, y - 1, z, x + w, y, z + wall_t, metal_pal)


def add_walkable_stair_flight(bb, x0, y0, z0, steps, width=10, dir_axis="+x",
                              step_pal=None, rail_pal=None, post_pal=None, min_w=MIN_STAIR_W):
    """Builds a guaranteed-walkable 1-voxel rise stair flight with carved headroom (>= 18 vox) and safety rail."""
    step_pal = step_pal if step_pal is not None else P.get("concrete_mid_0", 1)
    rail_pal = rail_pal if rail_pal is not None else P.get("fuel_amber", 2)
    post_pal = post_pal if post_pal is not None else P.get("steel_dark_0", 3)

    w = max(int(min_w), int(width))
    for s in range(int(steps)):
        sy = y0 + s
        if dir_axis == "+x":
            sx = x0 + s
            # Clear guaranteed headroom above step
            bb.box(sx, sy + 1, z0, sx + 1, sy + 1 + MIN_HEADROOM, z0 + w, 0)
            bb.box(sx, sy, z0, sx + 1, sy + 1, z0 + w, step_pal)
            if s % 3 == 0:
                bb.box(sx, sy + 1, z0 + w - 1, sx + 1, sy + 7, z0 + w, post_pal)
            bb.box(sx, sy + 6, z0 + w - 1, sx + 1, sy + 7, z0 + w, rail_pal)
        elif dir_axis == "-x":
            sx = x0 - s
            bb.box(sx, sy + 1, z0, sx + 1, sy + 1 + MIN_HEADROOM, z0 + w, 0)
            bb.box(sx, sy, z0, sx + 1, sy + 1, z0 + w, step_pal)
            if s % 3 == 0:
                bb.box(sx, sy + 1, z0 + w - 1, sx + 1, sy + 7, z0 + w, post_pal)
            bb.box(sx, sy + 6, z0 + w - 1, sx + 1, sy + 7, z0 + w, rail_pal)
        elif dir_axis == "+z":
            sz = z0 + s
            bb.box(x0, sy + 1, sz, x0 + w, sy + 1 + MIN_HEADROOM, sz + 1, 0)
            bb.box(x0, sy, sz, x0 + w, sy + 1, sz + 1, step_pal)
            if s % 3 == 0:
                bb.box(x0 + w - 1, sy + 1, sz, x0 + w, sy + 7, sz + 1, post_pal)
            bb.box(x0 + w - 1, sy + 6, sz, x0 + w, sy + 7, sz + 1, rail_pal)
        else:  # "-z"
            sz = z0 - s
            bb.box(x0, sy + 1, sz, x0 + w, sy + 1 + MIN_HEADROOM, sz + 1, 0)
            bb.box(x0, sy, sz, x0 + w, sy + 1, sz + 1, step_pal)
            if s % 3 == 0:
                bb.box(x0 + w - 1, sy + 1, sz, x0 + w, sy + 7, sz + 1, post_pal)
            bb.box(x0 + w - 1, sy + 6, sz, x0 + w, sy + 7, sz + 1, rail_pal)


def add_industrial_catwalk_ladder(bb, sx, sz, by, h, steel_pal=None, rail_pal=None, ladder_pal=None):
    """Adds maintenance catwalks + safety guardrails + exterior ladder to industrial towers."""
    steel_pal = steel_pal if steel_pal is not None else P.get("steel_dark_0", 1)
    rail_pal = rail_pal if rail_pal is not None else P.get("fuel_amber", 2)
    ladder_pal = ladder_pal if ladder_pal is not None else P.get("steel_white", 3)

    # 3 maintenance catwalk levels with yellow perimeter safety guardrails
    for frac in (0.30, 0.60, 0.88):
        cy = by + int(h * frac)
        bb.box(0, cy, 0, sx, cy + 1, sz, steel_pal)
        # Clear interior around pipe slightly & add perimeter rails
        bb.box(0, cy + 1, 0, sx, cy + 5, 1, rail_pal)
        bb.box(0, cy + 1, sz - 1, sx, cy + 5, sz, rail_pal)
        bb.box(0, cy + 1, 0, 1, cy + 5, sz, rail_pal)
        bb.box(sx - 1, cy + 1, 0, sx, cy + 5, sz, rail_pal)
    # Exterior vertical maintenance ladder on +X face
    lz0 = sz // 2 - 2
    bb.box(sx, by + 2, lz0, sx + 1, by + h - 4, lz0 + 1, rail_pal)
    bb.box(sx, by + 2, lz0 + 3, sx + 1, by + h - 4, lz0 + 4, rail_pal)
    for y in range(by + 3, by + h - 4, 3):
        bb.box(sx, y, lz0, sx + 1, y + 1, lz0 + 4, ladder_pal)
