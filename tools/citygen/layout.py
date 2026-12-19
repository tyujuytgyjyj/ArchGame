"""City layout: road network, bridges, blocks, lots, zones, airbase, marina, POIs.

All coordinates are engine coordinates (x east, y up, z south), metres.
Roads are axis-aligned so every block and lot lines up with the 25 cm voxel grid.
"""

import math
import random
from dataclasses import dataclass, field

import numpy as np

import terrain as T

VOXEL = 0.25

# Zones
Z_DOWNTOWN, Z_URBAN, Z_COASTAL, Z_INDUSTRIAL, Z_SUBURB, Z_PARK, Z_AIRBASE = range(7)
ZONE_NAMES = ["downtown", "urban", "coastal", "industrial", "suburb", "park", "airbase"]

# Road kinds
R_HIGHWAY, R_ARTERIAL, R_AVENUE, R_LOCAL, R_RUNWAY, R_TAXIWAY = range(6)
ROAD_WIDTH = {R_HIGHWAY: 26.0, R_ARTERIAL: 22.0, R_AVENUE: 16.0, R_LOCAL: 10.0, R_RUNWAY: 48.0, R_TAXIWAY: 22.0}
ROAD_SIDEWALK = {R_HIGHWAY: 3.2, R_ARTERIAL: 3.6, R_AVENUE: 3.2, R_LOCAL: 2.4, R_RUNWAY: 0.0, R_TAXIWAY: 0.0}

DOWNTOWN_C = (-150.0, 600.0)
PARK_RECT = (-1700.0, -300.0, -1180.0, 200.0)
AIRBASE_RECT = (-2540.0, 480.0, -1990.0, 2220.0)
CITY_X = (-3350.0, 3350.0)
CITY_Z = (-2650.0, 2400.0)


def snap(v):
    return round(v / VOXEL) * VOXEL


def snap_up(v):
    return math.ceil(v / VOXEL - 1e-9) * VOXEL


def snap_down(v):
    return math.floor(v / VOXEL + 1e-9) * VOXEL


def in_rect(x, z, r, m=0.0):
    return r[0] - m <= x <= r[2] + m and r[1] - m <= z <= r[3] + m


def rect_overlap(a, b, m=0.0):
    return not (a[2] + m <= b[0] or b[2] + m <= a[0] or a[3] + m <= b[1] or b[3] + m <= a[1])


@dataclass
class Road:
    id: int
    kind: int
    axis: str            # 'x': runs along x at fixed z;  'z': runs along z at fixed x
    c: float             # fixed coordinate
    a0: float
    a1: float
    width: float
    sidewalk: float
    pts: list = field(default_factory=list)      # [(x, y, z, bridge)]

    def rect(self):
        hw = self.width * 0.5 + self.sidewalk
        if self.axis == "x":
            return (self.a0, self.c - hw, self.a1, self.c + hw)
        return (self.c - hw, self.a0, self.c + hw, self.a1)


@dataclass
class Lot:
    x0: float
    z0: float
    x1: float
    z1: float
    front: str           # side facing the street: '+x', '-x', '+z', '-z'
    zone: int


@dataclass
class BuildingSpec:
    id: int
    kind: str
    zone: int
    x0: float            # footprint (metres, voxel-snapped)
    z0: float
    x1: float
    z1: float
    front: str
    base_y: float        # ground floor level
    found_y: float       # foundation bottom
    seed: int
    params: dict = field(default_factory=dict)


def zone_at(x, z, h):
    if in_rect(x, z, AIRBASE_RECT):
        return Z_AIRBASE
    if in_rect(x, z, PARK_RECT):
        return Z_PARK
    if math.hypot(x - DOWNTOWN_C[0], z - DOWNTOWN_C[1]) < 820.0:
        return Z_DOWNTOWN
    if x < -1850.0 and z > 850.0:
        return Z_INDUSTRIAL
    if z > 1480.0:
        return Z_COASTAL
    if h > 18.0 or z < -1150.0 or abs(x) > 2250.0:
        return Z_SUBURB
    return Z_URBAN


class Layout:
    def __init__(self, seed, density=1.0, area=None, log=print):
        self.rng = random.Random(seed)
        self.seed = seed
        self.density = density
        self.area = area          # optional (x0, z0, x1, z1) restriction for quick tests
        self.log = log
        self.roads = []
        self.intersections = []
        self.pads = []            # (kind, x0, z0, x1, z1, y)
        self.lots = []
        self.buildings = []
        self.green = []           # (x0, z0, x1, z1, zone) courtyards / parks
        self.pois = []            # (name, x, y, z, yaw)
        self.mission_sites = []   # (zone, building_id, x, y, z)
        self.rhf = T.RoadHeightField()
        self._bridge_ranges = {}

    # ------------------------------------------------------------- roads --
    def _major_lines(self):
        lines = []
        # (axis, c, a0, a1, kind)   'x' roads at fixed z
        lines.append(("x", 2050.0, -3600.0, 3600.0, R_HIGHWAY))
        for z in (1450.0, 850.0, 250.0, -350.0, -950.0, -1550.0):
            n = -z
            lim = 3200.0 if n < 1000.0 else 2400.0
            kind = R_ARTERIAL if z in (850.0, 250.0, -350.0) else R_AVENUE
            lines.append(("x", z, -lim, lim, kind))
            # continue as local roads to the city edge
            lines.append(("x", z, CITY_X[0], -lim, R_LOCAL))
            lines.append(("x", z, lim, CITY_X[1], R_LOCAL))
        for x in (-2600.0, -1800.0, -1100.0, -450.0, 150.0, 1150.0, 1950.0, 2750.0):
            top = 2150.0 if abs(x) < 1850.0 else 1350.0
            kind = R_ARTERIAL if x in (-450.0, 150.0, -1100.0) else R_AVENUE
            lines.append(("z", x, -top, 2050.0, kind))
            lines.append(("z", x, CITY_Z[0], -top, R_LOCAL))
        # ring roads (local) on the city edge
        lines.append(("x", CITY_Z[0], CITY_X[0], CITY_X[1], R_LOCAL))
        lines.append(("z", CITY_X[0], CITY_Z[0], 2050.0, R_LOCAL))
        lines.append(("z", CITY_X[1], CITY_Z[0], 2050.0, R_LOCAL))
        return lines

    def _cells(self):
        xb = [CITY_X[0], -2600.0, -1800.0, -1100.0, -450.0, 150.0, 1150.0, 1950.0, 2750.0, CITY_X[1]]
        zb = [CITY_Z[0], -1550.0, -950.0, -350.0, 250.0, 850.0, 1450.0, 2050.0, CITY_Z[1]]
        return xb, zb

    def _line_width(self, axis, c):
        """Width+sidewalk of the boundary line at fixed coordinate c (0 for the beach edge)."""
        if axis == "x" and c == CITY_Z[1]:
            return 0.0, 0.0
        best = (ROAD_WIDTH[R_LOCAL], ROAD_SIDEWALK[R_LOCAL])
        for (ax, cc, a0, a1, kind) in self._major_lines():
            if ax == axis and abs(cc - c) < 0.5 and kind != R_LOCAL:
                best = (ROAD_WIDTH[kind], ROAD_SIDEWALK[kind])
        return best

    def _local_spacing(self, zone, h):
        if zone == Z_DOWNTOWN:
            return 118.0
        if zone in (Z_URBAN, Z_COASTAL):
            return 150.0
        if zone == Z_INDUSTRIAL:
            return 210.0
        if h > 70.0:
            return 240.0
        return 175.0

    def build_roads(self):
        rng = self.rng
        lines = list(self._major_lines())
        xb, zb = self._cells()
        self.cell_locals = {}
        for i in range(len(xb) - 1):
            for j in range(len(zb) - 1):
                x0, x1, z0, z1 = xb[i], xb[i + 1], zb[j], zb[j + 1]
                cx, cz = (x0 + x1) * 0.5, (z0 + z1) * 0.5
                h = float(T.height(cx, cz))
                zone = zone_at(cx, cz, h)
                if zone in (Z_AIRBASE, Z_PARK):
                    self.cell_locals[(i, j)] = ([], [])
                    continue
                sp = self._local_spacing(zone, h)
                lx = []
                nx = int(round((x1 - x0) / sp)) - 1
                for k in range(1, nx + 1):
                    lx.append(snap(x0 + (x1 - x0) * k / (nx + 1) + rng.uniform(-9.0, 9.0)))
                lz = []
                nz = int(round((z1 - z0) / sp)) - 1
                for k in range(1, nz + 1):
                    lz.append(snap(z0 + (z1 - z0) * k / (nz + 1) + rng.uniform(-9.0, 9.0)))
                self.cell_locals[(i, j)] = (lx, lz)
                for x in lx:
                    lines.append(("z", x, z0, z1, R_LOCAL))
                for z in lz:
                    lines.append(("x", z, x0, x1, R_LOCAL))

        rid = 0
        for (axis, c, a0, a1, kind) in lines:
            for (p0, p1) in self._valid_pieces(axis, c, a0, a1, kind):
                r = Road(rid, kind, axis, c, p0, p1, ROAD_WIDTH[kind], ROAD_SIDEWALK[kind])
                self._profile(r)
                self.roads.append(r)
                rid += 1
        self._airbase_roads()
        self._find_intersections()
        nb = sum(1 for r in self.roads for p in r.pts if p[3])
        self.log(f"  roads: {len(self.roads)} pieces, {sum(abs(r.a1 - r.a0) for r in self.roads) / 1000:.1f} km, "
                 f"{len(self.intersections)} intersections, {nb} bridge samples")

    def _valid_pieces(self, axis, c, a0, a1, kind):
        step = 4.0
        a = np.arange(a0, a1 + 0.01, step)
        if axis == "x":
            X, Z = a, np.full_like(a, c)
        else:
            X, Z = np.full_like(a, c), a
        h = T.height(X, Z)
        water = (h < 0.35) | T.is_river(X, Z, 4.0)
        river = T.is_river(X, Z, 8.0)
        slp = T.slope(X, Z)
        ok = np.ones(len(a), dtype=bool)
        hw = ROAD_WIDTH[kind] * 0.5 + 6.0
        for i in range(len(a)):
            if in_rect(X[i], Z[i], AIRBASE_RECT, hw) or in_rect(X[i], Z[i], PARK_RECT, -hw):
                ok[i] = False
        if kind == R_LOCAL:
            ok &= slp < 0.32
            ok &= h < 175.0
        else:
            ok &= slp < 0.5
        if self.area is not None:
            ax0, az0, ax1, az1 = self.area
            ok &= (X >= ax0 - 200) & (X <= ax1 + 200) & (Z >= az0 - 200) & (Z <= az1 + 200)
        y = self.rhf.at(X, Z)
        bridge = np.zeros(len(a), dtype=bool)
        # water stretches: allowed only as short river crossings with land on both sides;
        # the bridge extends outward to the canyon rims so its ends never sit on a steep slope
        i = 0
        n = len(a)
        while i < n:
            if water[i]:
                j = i
                while j < n and water[j]:
                    j += 1
                is_riv = river[i:j].mean() > 0.5
                s0, s1 = i, j
                for _ in range(18):
                    if s0 > 0 and abs(y[s0] - y[s0 - 1]) / step > 0.10:
                        s0 -= 1
                    else:
                        break
                for _ in range(18):
                    if s1 < n - 1 and abs(y[s1] - y[s1 - 1]) / step > 0.10:
                        s1 += 1
                    else:
                        break
                length = (s1 - s0) * step
                banks = s0 > 0 and s1 < n and ok[s0 - 1] and ok[min(s1, n - 1)]
                if is_riv and length < 480.0 and banks:
                    bridge[s0:s1] = True
                    ok[s0:s1] = True
                else:
                    ok[i:j] = False
                i = j
            else:
                i += 1
        # never build a road steeper than 22% (outside bridges)
        grade = np.zeros(n)
        grade[1:] = np.abs(np.diff(y)) / step
        steep = (grade > 0.22) & ~bridge
        ok &= ~steep
        ok[:-1] &= ~steep[1:]
        self._bridge_ranges.setdefault((axis, c), [])
        k = 0
        while k < n:
            if bridge[k]:
                m0 = k
                while k < n and bridge[k]:
                    k += 1
                self._bridge_ranges[(axis, c)].append((a[m0] - 0.01, a[k - 1] + 0.01))
            else:
                k += 1
        pieces = []
        i = 0
        while i < n:
            if ok[i]:
                j = i
                while j < n and ok[j]:
                    j += 1
                p0, p1 = a[i], a[min(j, n - 1)] if j < n else a[n - 1]
                if p1 - p0 >= 30.0:
                    pieces.append((snap(p0), snap(p1)))
                i = j
            else:
                i += 1
        return pieces

    def _profile(self, r):
        step = 4.0
        a = np.arange(r.a0, r.a1 + 0.01, step)
        if a[-1] < r.a1 - 0.01:
            a = np.append(a, r.a1)
        if r.axis == "x":
            X, Z = a, np.full_like(a, r.c)
        else:
            X, Z = np.full_like(a, r.c), a
        y = self.rhf.at(X, Z)
        bridge = T.is_river(X, Z, 10.0)
        for (b0, b1) in self._bridge_ranges.get((r.axis, r.c), ()):
            bridge |= (a >= b0) & (a <= b1)
        r.pts = [(float(X[i]), float(y[i]), float(Z[i]), bool(bridge[i])) for i in range(len(a))]

    def _airbase_roads(self):
        y = T.AIRBASE_Y + 0.05
        rid = len(self.roads)
        runway = Road(rid, R_RUNWAY, "z", -2280.0, 700.0, 2050.0, 48.0, 0.0)
        runway.pts = [(-2280.0, y, float(z), False) for z in np.arange(700.0, 2050.01, 25.0)]
        self.roads.append(runway)
        for k, tz in enumerate((1960.0, 1520.0, 1100.0)):
            t = Road(rid + 1 + k, R_TAXIWAY, "x", tz, -2256.0, -2240.0, 22.0, 0.0)
            t.pts = [(float(x), y, tz, False) for x in np.arange(-2256.0, -2239.9, 4.0)]
            self.roads.append(t)
        self.pads.append(("apron", -2247.5, 1440.0, -2102.5, 2000.0, y))
        self.pads.append(("helipad", -2201.0, 1854.0, -2169.0, 1886.0, y))
        self.pads.append(("runway_shoulder", -2312.0, 700.0, -2304.0, 2050.0, y))
        self.pads.append(("runway_shoulder", -2256.0, 700.0, -2248.0, 2050.0, y))

    def _find_intersections(self):
        xs = [r for r in self.roads if r.axis == "x" and r.kind not in (R_RUNWAY, R_TAXIWAY)]
        zs = [r for r in self.roads if r.axis == "z" and r.kind not in (R_RUNWAY, R_TAXIWAY)]
        for a in xs:
            for b in zs:
                if a.a0 - 1 <= b.c <= a.a1 + 1 and b.a0 - 1 <= a.c <= b.a1 + 1:
                    y = float(self.rhf.at(b.c, a.c))
                    self.intersections.append((b.c, y, a.c, b.width + 2 * b.sidewalk, a.width + 2 * a.sidewalk, a.id, b.id))

    # ------------------------------------------------------------- terrain edits --
    def apply_to_heightmap(self, hm):
        for r in self.roads:
            if r.kind in (R_RUNWAY, R_TAXIWAY):
                continue
            x0, z0, x1, z1 = r.rect()
            pts = r.pts
            pa = np.array([(q[0] if r.axis == "x" else q[2]) for q in pts])
            py = np.array([q[1] for q in pts])
            if r.axis == "x":
                prof = lambda X, Z, pa=pa, py=py: np.interp(X, pa, py) - 0.02
            else:
                prof = lambda X, Z, pa=pa, py=py: np.interp(Z, pa, py) - 0.02
            # flatten in runs of non-bridge samples: the corridor is level across its width
            run = []
            for p in pts + [(0, 0, 0, True)]:
                if not p[3]:
                    run.append(p)
                    continue
                if len(run) >= 2:
                    if r.axis == "x":
                        hm.flatten_rect(run[0][0], z0, run[-1][0], z1, prof, blend=8.0, surf=T.SURF_ASPHALT)
                    else:
                        hm.flatten_rect(x0, run[0][2], x1, run[-1][2], prof, blend=8.0, surf=T.SURF_ASPHALT)
                run = []
            # sidewalks painted as their own surface class
            hw = r.width * 0.5
            if r.sidewalk > 0:
                if r.axis == "x":
                    for s in (-1, 1):
                        za, zb = sorted((r.c + s * hw, r.c + s * (hw + r.sidewalk)))
                        self._paint_nonbridge(hm, r, lambda a0, a1: (a0, za, a1, zb), T.SURF_SIDEWALK)
                else:
                    for s in (-1, 1):
                        xa, xb = sorted((r.c + s * hw, r.c + s * (hw + r.sidewalk)))
                        self._paint_nonbridge(hm, r, lambda a0, a1: (xa, a0, xb, a1), T.SURF_SIDEWALK)
        # level patch at every intersection (both corridors meet at the centre height)
        for (x, iy, z, sx, sz, ra, rb) in self.intersections:
            if self.roads[ra].pts and self.roads[rb].pts:
                hm.flatten_rect(x - sx * 0.5, z - sz * 0.5, x + sx * 0.5, z + sz * 0.5,
                                lambda X, Z, iy=iy: np.full_like(X, iy - 0.02), blend=10.0, surf=T.SURF_ASPHALT)
        y = T.AIRBASE_Y
        for r in self.roads:
            if r.kind in (R_RUNWAY, R_TAXIWAY):
                x0, z0, x1, z1 = r.rect()
                hm.flatten_rect(x0, z0, x1, z1, lambda X, Z: np.full_like(X, y), blend=4.0, surf=T.SURF_RUNWAY)
        for (kind, x0, z0, x1, z1, py) in self.pads:
            surf = T.SURF_RUNWAY if kind != "plaza" else T.SURF_PLAZA
            hm.flatten_rect(x0, z0, x1, z1, lambda X, Z, py=py: np.full_like(X, py - 0.05), blend=4.0, surf=surf)
        for (x0, z0, x1, z1, zone) in self.green:
            hm.paint_rect(x0, z0, x1, z1, T.SURF_PARK)

    def _paint_nonbridge(self, hm, r, rect_fn, surf):
        run = []
        for p in r.pts + [(0, 0, 0, True)]:
            if not p[3]:
                run.append(p)
                continue
            if len(run) >= 2:
                a0 = run[0][0] if r.axis == "x" else run[0][2]
                a1 = run[-1][0] if r.axis == "x" else run[-1][2]
                hm.paint_rect(*rect_fn(a0, a1), surf)
            run = []

    # ------------------------------------------------------------- blocks & lots --
    LOT_PARAMS = {
        Z_DOWNTOWN:   (34.0, 58.0, 58.0),   # frontage min, max, depth max
        Z_URBAN:      (18.0, 34.0, 40.0),
        Z_COASTAL:    (22.0, 40.0, 44.0),
        Z_INDUSTRIAL: (40.0, 90.0, 70.0),
        Z_SUBURB:     (17.0, 27.0, 30.0),
    }

    def build_lots(self):
        xb, zb = self._cells()
        for i in range(len(xb) - 1):
            for j in range(len(zb) - 1):
                lx, lz = self.cell_locals.get((i, j), ([], []))
                xs = [xb[i]] + lx + [xb[i + 1]]
                zs = [zb[j]] + lz + [zb[j + 1]]
                for a in range(len(xs) - 1):
                    for b in range(len(zs) - 1):
                        self._block(xs[a], xs[a + 1], zs[b], zs[b + 1],
                                    left_major=(a == 0), right_major=(a == len(xs) - 2),
                                    top_major=(b == 0), bottom_major=(b == len(zs) - 2))
        self.log(f"  lots: {len(self.lots)} buildable, {len(self.green)} green areas")

    def _inset(self, axis, c, is_major):
        if is_major:
            w, s = self._line_width(axis, c)
        else:
            w, s = ROAD_WIDTH[R_LOCAL], ROAD_SIDEWALK[R_LOCAL]
        return w * 0.5 + s

    def _block(self, x0, x1, z0, z1, left_major, right_major, top_major, bottom_major):
        bx0 = snap_up(x0 + self._inset("z", x0, left_major))
        bx1 = snap_down(x1 - self._inset("z", x1, right_major))
        bz0 = snap_up(z0 + self._inset("x", z0, top_major))
        bz1 = snap_down(z1 - self._inset("x", z1, bottom_major))
        if bx1 - bx0 < 14.0 or bz1 - bz0 < 14.0:
            return
        cx, cz = (bx0 + bx1) * 0.5, (bz0 + bz1) * 0.5
        if self.area is not None and not rect_overlap((bx0, bz0, bx1, bz1), self.area):
            return
        if rect_overlap((bx0, bz0, bx1, bz1), AIRBASE_RECT, 40.0):
            return
        zone = zone_at(cx, cz, float(T.height(cx, cz)))
        if zone == Z_PARK or rect_overlap((bx0, bz0, bx1, bz1), PARK_RECT):
            if in_rect(cx, cz, PARK_RECT):
                self.green.append((bx0, bz0, bx1, bz1, Z_PARK))
            return
        fmin, fmax, dmax = self.LOT_PARAMS[zone]
        w, d = bx1 - bx0, bz1 - bz0
        rng = self.rng
        rows = []
        if w >= d:   # long side along x: rows face -z and +z streets
            if d > dmax * 1.25:
                rd = min(dmax, d * 0.5)
                rows.append(("x", bx0, bz0, bx1, bz0 + rd, "-z"))
                rows.append(("x", bx0, bz1 - rd, bx1, bz1, "+z"))
                if d - 2 * rd > 8.0:
                    self.green.append((bx0, bz0 + rd, bx1, bz1 - rd, zone))
            else:
                rows.append(("x", bx0, bz0, bx1, bz1, "-z" if rng.random() < 0.5 else "+z"))
        else:
            if w > dmax * 1.25:
                rd = min(dmax, w * 0.5)
                rows.append(("z", bx0, bz0, bx0 + rd, bz1, "-x"))
                rows.append(("z", bx1 - rd, bz0, bx1, bz1, "+x"))
                if w - 2 * rd > 8.0:
                    self.green.append((bx0 + rd, bz0, bx1 - rd, bz1, zone))
            else:
                rows.append(("z", bx0, bz0, bx1, bz1, "-x" if rng.random() < 0.5 else "+x"))
        for (ax, rx0, rz0, rx1, rz1, front) in rows:
            length = (rx1 - rx0) if ax == "x" else (rz1 - rz0)
            pos = 0.0
            while length - pos >= fmin:
                f = rng.uniform(fmin, fmax)
                if length - pos - f < fmin:
                    f = length - pos
                f = snap(f)
                if ax == "x":
                    lot = Lot(rx0 + pos, rz0, rx0 + pos + f, rz1, front, zone)
                else:
                    lot = Lot(rx0, rz0 + pos, rx1, rz0 + pos + f, front, zone)
                pos += f
                lot.zone = zone_at((lot.x0 + lot.x1) * 0.5, (lot.z0 + lot.z1) * 0.5,
                                   float(T.height((lot.x0 + lot.x1) * 0.5, (lot.z0 + lot.z1) * 0.5)))
                if lot.zone in (Z_PARK, Z_AIRBASE):
                    continue
                if self._buildable(lot):
                    self.lots.append(lot)
                else:
                    self.green.append((lot.x0, lot.z0, lot.x1, lot.z1, lot.zone))

    def _buildable(self, lot):
        xs = np.array([lot.x0, lot.x1, lot.x0, lot.x1, (lot.x0 + lot.x1) * 0.5])
        zs = np.array([lot.z0, lot.z0, lot.z1, lot.z1, (lot.z0 + lot.z1) * 0.5])
        h = T.height(xs, zs)
        if h.min() < 1.6 or h.max() > 165.0:
            return False
        if T.is_river(xs, zs, 22.0).any():
            return False
        if h.max() - h.min() > max(3.0, 0.28 * max(lot.x1 - lot.x0, lot.z1 - lot.z0)):
            return False
        # keep beachfront lots off the sand
        if (zs > T.coast_z(xs) - 70.0).any() and h.min() < 4.0:
            return False
        return True

    # ------------------------------------------------------------- buildings --
    def assign_buildings(self, hm):
        rng = self.rng
        bid = 0
        dens = self.density
        for lot in self.lots:
            z = lot.zone
            cx, cz = (lot.x0 + lot.x1) * 0.5, (lot.z0 + lot.z1) * 0.5
            lw, ld = lot.x1 - lot.x0, lot.z1 - lot.z0
            r = rng.random()
            if z == Z_SUBURB and rng.random() > 0.80 * dens:
                self.green.append((lot.x0, lot.z0, lot.x1, lot.z1, z))
                continue
            if z == Z_DOWNTOWN:
                dc = math.hypot(cx - DOWNTOWN_C[0], cz - DOWNTOWN_C[1]) / 820.0
                p_tower = 0.62 * (1.0 - dc) ** 1.3 * dens
                if r < p_tower and min(lw, ld) >= 30.0:
                    kind = "tower"
                elif r < p_tower + 0.42:
                    kind = "office"
                elif r < p_tower + 0.62:
                    kind = "shop"
                else:
                    kind = "apartment"
            elif z == Z_URBAN:
                kind = "apartment" if r < 0.50 else ("shop" if r < 0.76 else ("office" if r < 0.90 else "house"))
            elif z == Z_COASTAL:
                if r < 0.07 and min(lw, ld) >= 30.0:
                    kind = "tower"
                elif r < 0.62:
                    kind = "apartment"
                elif r < 0.86:
                    kind = "shop"
                else:
                    kind = "office"
            elif z == Z_INDUSTRIAL:
                kind = "warehouse" if r < 0.86 else "office"
            else:
                kind = "house" if r < 0.93 else "shop"
            spec = self._make_spec(bid, kind, lot, hm)
            if spec is None:
                continue
            self.buildings.append(spec)
            if kind in ("warehouse", "office", "apartment", "shop", "tower"):
                self.mission_sites.append((z, bid, cx, spec.base_y, cz))
            bid += 1
        self._special_structures(hm, bid)
        counts = {}
        for b in self.buildings:
            counts[b.kind] = counts.get(b.kind, 0) + 1
        self.log("  buildings: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))

    def _make_spec(self, bid, kind, lot, hm):
        rng = self.rng
        lw, ld = lot.x1 - lot.x0, lot.z1 - lot.z0
        setback = {"tower": rng.uniform(1.0, 4.0), "office": rng.uniform(0.0, 2.5), "shop": 0.0,
                   "apartment": rng.uniform(0.0, 3.0), "house": rng.uniform(3.0, 5.5),
                   "warehouse": rng.uniform(3.0, 8.0)}[kind]
        side = {"tower": 2.0, "office": 0.5, "shop": 0.0, "apartment": 1.0, "house": 2.5, "warehouse": 4.0}[kind]
        x0, z0, x1, z1 = lot.x0 + side, lot.z0 + side, lot.x1 - side, lot.z1 - side
        if lot.front == "-z":
            z0 = lot.z0 + setback
        elif lot.front == "+z":
            z1 = lot.z1 - setback
        elif lot.front == "-x":
            x0 = lot.x0 + setback
        else:
            x1 = lot.x1 - setback
        # cap building depth by type
        maxd = {"tower": 50.0, "office": 40.0, "shop": 26.0, "apartment": 22.0, "house": 14.0, "warehouse": 60.0}[kind]
        maxw = {"tower": 50.0, "office": 56.0, "shop": 34.0, "apartment": 40.0, "house": 16.0, "warehouse": 90.0}[kind]
        if lot.front in ("-z", "+z"):
            if z1 - z0 > maxd:
                if lot.front == "-z":
                    z1 = z0 + maxd
                else:
                    z0 = z1 - maxd
            if x1 - x0 > maxw:
                c = (x0 + x1) * 0.5
                x0, x1 = c - maxw * 0.5, c + maxw * 0.5
        else:
            if x1 - x0 > maxd:
                if lot.front == "-x":
                    x1 = x0 + maxd
                else:
                    x0 = x1 - maxd
            if z1 - z0 > maxw:
                c = (z0 + z1) * 0.5
                z0, z1 = c - maxw * 0.5, c + maxw * 0.5
        x0, z0, x1, z1 = snap(x0), snap(z0), snap(x1), snap(z1)
        if x1 - x0 < 7.0 or z1 - z0 < 7.0:
            return None
        if kind == "tower" and min(x1 - x0, z1 - z0) < 22.0:
            kind = "office"
        top = hm.max_in_rect(x0, z0, x1, z1)
        low = hm.min_in_rect(x0, z0, x1, z1)
        base = math.ceil((top + 0.10) / VOXEL) * VOXEL
        found = math.floor((low - 1.5) / VOXEL) * VOXEL
        params = self._params(kind, lot.zone, x0, z0, x1, z1)
        return BuildingSpec(bid, kind, lot.zone, x0, z0, x1, z1, lot.front, base, found,
                            self.rng.randrange(1 << 30), params)

    def _params(self, kind, zone, x0, z0, x1, z1):
        rng = self.rng
        if kind == "tower":
            cx, cz = (x0 + x1) * 0.5, (z0 + z1) * 0.5
            dc = min(1.0, math.hypot(cx - DOWNTOWN_C[0], cz - DOWNTOWN_C[1]) / 820.0)
            hmax = 90.0 + 160.0 * (1.0 - dc) ** 1.6
            height = rng.uniform(0.62, 1.0) * hmax if zone == Z_DOWNTOWN else rng.uniform(60.0, 95.0)
            return {"height": height}
        if kind == "office":
            return {"floors": rng.randint(5, 16) if zone == Z_DOWNTOWN else rng.randint(3, 9)}
        if kind == "apartment":
            return {"floors": rng.randint(5, 12) if zone in (Z_URBAN, Z_COASTAL) else rng.randint(4, 9)}
        if kind == "shop":
            return {"floors": rng.choice((1, 2, 2, 3, 3, 4))}
        if kind == "house":
            return {"floors": rng.choice((1, 2, 2, 2, 3))}
        return {}

    def _special_structures(self, hm, bid):
        """Airbase, ICBM pad, marina piers, river bridges as voxel structures."""
        y = T.AIRBASE_Y
        rng = self.rng

        def add(kind, x0, z0, x1, z1, params, base=y, zone=Z_AIRBASE, front="-x"):
            nonlocal bid
            x0, z0, x1, z1 = snap(x0), snap(z0), snap(x1), snap(z1)
            low = hm.min_in_rect(x0, z0, x1, z1)
            found = math.floor((min(low, base) - 1.5) / VOXEL) * VOXEL
            b = BuildingSpec(bid, kind, zone, x0, z0, x1, z1, front, snap(base), found,
                             rng.randrange(1 << 30), params)
            self.buildings.append(b)
            bid += 1
            return b

        def in_area(x0, z0, x1, z1):
            return self.area is None or rect_overlap((x0, z0, x1, z1), self.area)

        if in_area(*AIRBASE_RECT[:2], *AIRBASE_RECT[2:]):
            for hz in (1780.0, 1660.0, 1540.0):
                add("hangar", -2152.0, hz - 34.0, -2098.0, hz + 34.0, {}, front="-x")
            add("atc_tower", -2146.0, 1864.0, -2134.0, 1876.0, {})
            hq = add("hq", -2182.0, 1930.0, -2158.0, 1950.0, {}, front="-x")
            for fz in (1995.0, 2025.0):
                add("fuel_tank", -2143.0, fz - 8.0, -2127.0, fz + 8.0, {"radius": 7.5})
            pad = add("icbm_pad", -2158.0, 1234.0, -2122.0, 1266.0, {})
            self.pois += [
                ("spawn_player", -2198.0, y, 1945.0, math.radians(90)),
                ("hq_terminal", -2185.0, y, 1940.0, 0.0),
                ("hq_building", (hq.x0 + hq.x1) / 2, y, (hq.z0 + hq.z1) / 2, 0.0),
                ("runway_start", -2280.0, y + 0.05, 2050.0, 0.0),
                ("runway_end", -2280.0, y + 0.05, 700.0, 0.0),
                ("b52_parking", -2280.0, y + 0.05, 1995.0, 0.0),
                ("humvee_spawn", -2199.0, y + 0.05, 1955.0, 0.0),
                ("icbm_pad", (pad.x0 + pad.x1) / 2, y, (pad.z0 + pad.z1) / 2, 0.0),
                ("helipad", -2185.0, y + 0.05, 1870.0, 0.0),
            ]
        # marina piers (wood decks on concrete pilings), starting at the shoreline
        road_rects = [rr.rect() for rr in self.roads if not any(q[3] for q in rr.pts)]
        for px0 in (-480.0, -240.0, 0.0):
            px = px0
            for dx in (0.0, 24.0, -24.0, 48.0, -48.0):
                cand = (px0 + dx - 6.0, 2060.0, px0 + dx + 6.0, 2300.0)
                if not any(rect_overlap(cand, rr) for rr in road_rects):
                    px = px0 + dx
                    break
            zs = np.arange(1900.0, 2600.0, 2.0)
            h = T.height(np.full_like(zs, px), zs)
            idx = int(np.argmax(h < 0.6))
            hw_edge = 2050.0 + ROAD_WIDTH[R_HIGHWAY] * 0.5 + ROAD_SIDEWALK[R_HIGHWAY] + 2.0
            zst = max(float(zs[idx]) - 8.0, snap_up(hw_edge))
            if in_area(px - 5, zst, px + 5, zst + 210):
                add("pier", px - 5.0, zst, px + 5.0, zst + 210.0, {}, base=1.25, zone=Z_COASTAL, front="-z")
                self.pois.append(("marina_pier", px, 1.4, zst + 100.0, 0.0))
        # bridges (voxel decks) for every bridge stretch on the road network
        nbr = 0
        for r in self.roads:
            run = []
            run_idx = []
            for pi, p in enumerate(r.pts + [(0, 0, 0, False)]):
                if p[3]:
                    run.append(p)
                    run_idx.append(pi)
                    continue
                if run:
                    # deck runs straight between the abutments, never below 10 m clearance
                    i0, i1 = run_idx[0] - 1, run_idx[-1] + 1
                    ya = r.pts[i0][1] if i0 >= 0 else run[0][1]
                    yb = r.pts[i1][1] if i1 < len(r.pts) else run[-1][1]
                    hw0 = r.width * 0.5 + r.sidewalk
                    xs0 = (run[0][0] - 8.0, run[-1][0] + 8.0) if r.axis == "x" else (r.c - hw0, r.c + hw0)
                    zs0 = (r.c - hw0, r.c + hw0) if r.axis == "x" else (run[0][2] - 8.0, run[-1][2] + 8.0)
                    low = hm.min_in_rect(snap(xs0[0]), snap(zs0[0]), snap(xs0[1]), snap(zs0[1]))
                    n_run = len(run_idx)
                    # fill canyons with the rim-to-rim line, otherwise follow the road field
                    # (which already ramps up to deck clearance over the river)
                    deck = [max(run[k][1], ya + (yb - ya) * (k + 1) / (n_run + 1)) for k in range(n_run)]
                    found = math.floor((min(low, min(deck)) - 1.5) / VOXEL) * VOXEL
                    for k, pi2 in enumerate(run_idx):
                        q = r.pts[pi2]
                        r.pts[pi2] = (q[0], found + round((deck[k] - found) / VOXEL) * VOXEL, q[2], True)
                    run = [r.pts[k] for k in run_idx]
                if len(run) >= 3:
                    hw = r.width * 0.5 + r.sidewalk
                    if r.axis == "x":
                        x0, x1 = run[0][0] - 8.0, run[-1][0] + 8.0
                        z0, z1 = r.c - hw, r.c + hw
                    else:
                        z0, z1 = run[0][2] - 8.0, run[-1][2] + 8.0
                        x0, x1 = r.c - hw, r.c + hw
                    if in_area(x0, z0, x1, z1):
                        deck = [(q[0], q[1], q[2]) for q in run]
                        add("bridge", x0, z0, x1, z1,
                            {"axis": r.axis, "deck": deck, "width": r.width, "sidewalk": r.sidewalk,
                             "towers": r.kind == 0},
                            base=min(min(q[1] for q in run), low), zone=Z_URBAN, front="-z")
                        nbr += 1
                run = []
                run_idx = []
        self.log(f"  special structures: {nbr} bridges, airbase, piers")

    def finish_pois(self):
        rng = self.rng
        # Grad truck / vehicle spawns: points on arterial roads, spread around the map
        arts = [r for r in self.roads if r.kind in (R_ARTERIAL, R_HIGHWAY) and len(r.pts) > 20]
        rng.shuffle(arts)
        for r in arts[:14]:
            p = r.pts[len(r.pts) // 2]
            if p[3]:
                continue
            off = r.width * 0.25
            if r.axis == "x":
                self.pois.append(("vehicle_spawn", p[0], p[1], p[2] - off, math.radians(90)))
            else:
                self.pois.append(("vehicle_spawn", p[0] + off, p[1], p[2], 0.0))
        best = min(self.intersections, key=lambda it: math.hypot(it[0] - DOWNTOWN_C[0], it[2] - DOWNTOWN_C[1]))
        self.pois.append(("downtown_center", best[0], best[1], best[2], 0.0))
        bx = -900.0
        zs = np.arange(1900.0, 2700.0, 2.0)
        h = T.height(np.full_like(zs, bx), zs)
        sz = float(zs[int(np.argmax(h < 1.2))])
        self.pois.append(("beach", bx, float(T.height(bx, sz - 20)), sz - 20.0, 0.0))
        self.pois.append(("central_park", (PARK_RECT[0] + PARK_RECT[2]) / 2,
                          float(T.height(-1440.0, -50.0)), (PARK_RECT[1] + PARK_RECT[3]) / 2, 0.0))
