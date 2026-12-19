"""Analytic terrain for the 8x8 km coastal city (vectorized with numpy).

Coordinate conventions
----------------------
The generator works directly in ENGINE coordinates: x = east, y = up, z = south.
(The old Blender script used x east / y north / z up; engine z = -blender y.)
Sea level is y = 0. The city spans roughly x, z in [-4000, 4000]; the terrain
heightmap covers [-4096, 4096] so the sea continues to the edge of the map.

The shapes (northern hills, river, coastline, marina bay, flat airbase)
reproduce the original world so existing gameplay positions still line up.
"""

import numpy as np

SEA_LEVEL = 0.0

# Terrain surface classes written to terrain.bin (see docs/WORLD_FORMAT.md).
SURF_GRASS, SURF_SAND, SURF_ROCK, SURF_DIRT, SURF_FOREST, SURF_ASPHALT, SURF_SIDEWALK, \
    SURF_SEABED, SURF_RIVERBED, SURF_PARK, SURF_PLAZA, SURF_RUNWAY, SURF_SCRUB = range(13)

# Airbase plateau (engine coords). Matches the original world.
AIRBASE_X0, AIRBASE_X1 = -2460.0, -2080.0
AIRBASE_Z0, AIRBASE_Z1 = 560.0, 2140.0
AIRBASE_Y = 8.0


def _smoothstep(e0, e1, x):
    t = np.clip((x - e0) / (e1 - e0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def river_center_x(z):
    n = -np.asarray(z, dtype=np.float64)
    return 680.0 + 340.0 * np.sin(n * 0.00075 + 0.5) + 140.0 * np.cos(n * 0.0017)


def river_half_width(z):
    n = -np.asarray(z, dtype=np.float64)
    t = np.clip((-n + 1500.0) / 4500.0, 0.0, 1.0)
    return 42.0 + 95.0 * t ** 1.6


def coast_z(x):
    """z of the shoreline reference line (land is at z < coast_z)."""
    x = np.asarray(x, dtype=np.float64)
    cy = -2380.0 + 185.0 * np.sin(x * 0.00095) + 95.0 * np.cos(x * 0.0023 + 0.6)
    cy += np.exp(-((x + 120.0) / 720.0) ** 2) * 260.0  # marina bay
    return -cy


def height(x, z):
    """Terrain height in metres at engine (x, z). Accepts scalars or arrays."""
    x = np.asarray(x, dtype=np.float64)
    z = np.asarray(z, dtype=np.float64)
    n = -z  # north coordinate of the original design
    n1 = np.sin(x * 0.00085 + 0.4) * np.cos(n * 0.00078 - 0.3)
    n2 = 0.5 * np.sin(x * 0.0021 - n * 0.0016 + 1.1)
    n3 = 0.25 * np.cos(x * 0.0047 + n * 0.0041 - 0.7)
    n4 = 0.12 * np.sin(x * 0.0105 - n * 0.0092)
    fbm = n1 + n2 + n3 + n4

    zz = 4.2 + 2.4 * fbm
    north_mask = _smoothstep(850.0, 3600.0, n)
    ridge = np.abs(np.sin(x * 0.00095 + n * 0.00045)) ** 1.4
    zz = zz + north_mask * (95.0 + 115.0 * ridge + 38.0 * fbm)
    side = np.maximum(0.0, np.abs(x) - 2100.0)
    side_mask = _smoothstep(0.0, 1850.0, side) * _smoothstep(-2400.0, -900.0, n)
    zz = zz + side_mask * (65.0 + 62.0 * np.abs(np.cos(n * 0.0011 + x * 0.0007)) + 22.0 * fbm)
    zz = zz + np.exp(-((x + 1750.0) ** 2 + (n - 950.0) ** 2) / (1100.0 ** 2)) * 42.0

    dt = np.hypot(x + 150.0, n + 600.0)
    dt_flat = 1.0 - _smoothstep(450.0, 1450.0, dt)
    zz = zz * (1.0 - 0.78 * dt_flat) + 6.0 * (0.78 * dt_flat)

    rx = river_center_x(z)
    rw = river_half_width(z)
    dr = np.abs(x - rx)
    bank_t = (1.0 - _smoothstep(rw * 0.55, rw * 2.3, dr)) * (n > -2700.0)
    bed = -4.2 + 1.8 * _smoothstep(900.0, 3600.0, n)
    zz = zz * (1.0 - bank_t) + bed * bank_t

    cn = -coast_z(x)  # coast in north coordinate
    sea_t = 1.0 - _smoothstep(cn - 380.0, cn + 220.0, n)
    seabed = -18.0 * sea_t ** 1.45 + 1.5 * (1.0 - sea_t)
    zz = zz * (1.0 - sea_t) + seabed * sea_t

    # Beach dunes on the land side of the shoreline (new: wind-shaped dune rows)
    dune_band = _smoothstep(cn + 35.0, cn + 80.0, n) * (1.0 - _smoothstep(cn + 150.0, cn + 230.0, n))
    dune = np.maximum(0.0, np.sin(x * 0.021 + 0.8 * np.sin(n * 0.013) + 0.3 * np.sin(x * 0.0041))) ** 2
    zz = zz + dune_band * (1.4 * dune + 0.35 * np.sin(x * 0.11 + n * 0.07))

    # Flat airbase plateau
    adx = np.maximum(0.0, np.maximum(AIRBASE_X0 - x, x - AIRBASE_X1))
    adz = np.maximum(0.0, np.maximum(AIRBASE_Z0 - z, z - AIRBASE_Z1))
    ad = np.hypot(adx, adz)
    ab_t = 1.0 - _smoothstep(0.0, 160.0, ad)
    zz = zz * (1.0 - ab_t) + AIRBASE_Y * ab_t
    return zz


def is_river(x, z, margin=0.0):
    x = np.asarray(x, dtype=np.float64)
    z = np.asarray(z, dtype=np.float64)
    return (np.abs(x - river_center_x(z)) < river_half_width(z) + margin) & (-z > -2700.0)


def is_water(x, z, margin=0.0):
    return (height(x, z) < 0.35) | is_river(x, z, margin)


def slope(x, z, step=4.0):
    gx = (height(x + step, z) - height(x - step, z)) / (2 * step)
    gz = (height(x, z + step) - height(x, z - step)) / (2 * step)
    return np.hypot(gx, gz)


def box_blur(a, r):
    """Separable box blur with radius r cells, edge-clamped. Two passes ~ gaussian."""
    if r <= 0:
        return a.copy()
    out = a.astype(np.float64)
    for _ in range(2):
        for axis in (0, 1):
            pad = [(0, 0), (0, 0)]
            pad[axis] = (r + 1, r)
            p = np.pad(out, pad, mode="edge")
            c = np.cumsum(p, axis=axis)
            if axis == 0:
                out = (c[2 * r + 1:, :] - c[:-2 * r - 1, :]) / (2 * r + 1)
            else:
                out = (c[:, 2 * r + 1:] - c[:, :-2 * r - 1]) / (2 * r + 1)
    return out


class RoadHeightField:
    """Smooth height field roads are built on. Every road samples the same field,
    so crossing roads always meet at the same height. Near the river the field
    rises to bridge-deck clearance so roads ramp up onto bridges."""

    CELL = 8.0
    ORIGIN = -4096.0
    N = 1025

    def __init__(self):
        c = self.ORIGIN + np.arange(self.N) * self.CELL
        X, Z = np.meshgrid(c, c)  # [z, x]
        t = height(X, Z)
        land = np.maximum(t, 0.6)
        smooth = box_blur(land, 4)  # ~ +-48 m
        river = is_river(X, Z, margin=6.0).astype(np.float64)
        river_w = np.clip(box_blur(river, 9) * 3.2, 0.0, 1.0)  # ~ 150 m ramps
        deck = 10.5 * river_w
        h = np.maximum(smooth, deck)
        for _ in range(2):
            # on land never sink a road below the ground; over the river keep deck clearance
            h = np.where(river > 0.5, np.maximum(h, 10.0), np.maximum(h, t + 0.05))
            h = box_blur(h, 1)
        self.h = np.where(river > 0.5, np.maximum(h, 10.0), np.maximum(h, t + 0.05))

    def at(self, x, z):
        fx = (np.asarray(x, dtype=np.float64) - self.ORIGIN) / self.CELL
        fz = (np.asarray(z, dtype=np.float64) - self.ORIGIN) / self.CELL
        ix = np.clip(np.floor(fx).astype(int), 0, self.N - 2)
        iz = np.clip(np.floor(fz).astype(int), 0, self.N - 2)
        tx = np.clip(fx - ix, 0, 1)
        tz = np.clip(fz - iz, 0, 1)
        h = self.h
        a = h[iz, ix] * (1 - tx) + h[iz, ix + 1] * tx
        b = h[iz + 1, ix] * (1 - tx) + h[iz + 1, ix + 1] * tx
        return a * (1 - tz) + b * tz


class Heightmap:
    """Baked 4097 x 4097 heightmap (2 m spacing) + surface-class map."""

    N = 4097
    SPACING = 2.0
    ORIGIN = -4096.0

    def __init__(self, log=print):
        n = self.N
        self.h = np.zeros((n, n), dtype=np.float32)   # [z, x]
        xs = self.ORIGIN + np.arange(n) * self.SPACING
        band = 256
        for j0 in range(0, n, band):
            j1 = min(n, j0 + band)
            zs = self.ORIGIN + np.arange(j0, j1) * self.SPACING
            X, Z = np.meshgrid(xs, zs)
            self.h[j0:j1] = height(X, Z).astype(np.float32)
        self.surf = np.zeros((n, n), dtype=np.uint8)
        self._classify(xs)

    def _classify(self, xs):
        n = self.N
        h = self.h
        gz, gx = np.gradient(h, self.SPACING)
        slp = np.hypot(gx, gz)
        surf = self.surf
        surf[:] = SURF_GRASS
        band = 256
        for j0 in range(0, n, band):
            j1 = min(n, j0 + band)
            zs = self.ORIGIN + np.arange(j0, j1) * self.SPACING
            X, Z = np.meshgrid(xs, zs)
            hh = h[j0:j1]
            s = slp[j0:j1]
            cz = coast_z(X)
            coastal = Z > cz - 260.0
            noise = np.sin(X * 0.013 + np.sin(Z * 0.009) * 2.0) * np.cos(Z * 0.011 - X * 0.004)
            o = surf[j0:j1]
            o[(hh > 60.0) & (noise > -0.2)] = SURF_FOREST
            o[(hh > 25.0) & (hh <= 60.0) & (noise > 0.35)] = SURF_FOREST
            o[(hh > 18.0) & (noise < -0.55)] = SURF_DIRT
            o[coastal & (hh < 7.5) & (hh >= 0.0)] = SURF_SAND
            o[coastal & (hh >= 7.5) & (hh < 10.0)] = SURF_SCRUB
            o[(s > 0.55) | (hh > 170.0)] = SURF_ROCK
            o[hh < 0.0] = SURF_SEABED
            riv = is_river(X, Z) & (hh < 1.0)
            o[riv] = SURF_RIVERBED

    # --- edits made by the layout (roads, pads, lots) ---
    def _cells(self, x0, z0, x1, z1):
        i0 = int(np.clip(np.floor((x0 - self.ORIGIN) / self.SPACING), 0, self.N - 1))
        i1 = int(np.clip(np.ceil((x1 - self.ORIGIN) / self.SPACING), 0, self.N - 1))
        j0 = int(np.clip(np.floor((z0 - self.ORIGIN) / self.SPACING), 0, self.N - 1))
        j1 = int(np.clip(np.ceil((z1 - self.ORIGIN) / self.SPACING), 0, self.N - 1))
        return i0, i1 + 1, j0, j1 + 1

    def flatten_rect(self, x0, z0, x1, z1, y_func, blend=6.0, surf=None, surf_inset=0.0):
        """Set heights inside the rect to y_func(X, Z); blend outside over `blend` m."""
        i0, i1, j0, j1 = self._cells(x0 - blend, z0 - blend, x1 + blend, z1 + blend)
        xs = self.ORIGIN + np.arange(i0, i1) * self.SPACING
        zs = self.ORIGIN + np.arange(j0, j1) * self.SPACING
        X, Z = np.meshgrid(xs, zs)
        dx = np.maximum(0.0, np.maximum(x0 - X, X - x1))
        dz = np.maximum(0.0, np.maximum(z0 - Z, Z - z1))
        d = np.hypot(dx, dz)
        w = 1.0 - _smoothstep(0.0, max(blend, 1e-3), d)
        target = y_func(np.clip(X, x0, x1), np.clip(Z, z0, z1))
        cur = self.h[j0:j1, i0:i1]
        self.h[j0:j1, i0:i1] = (cur * (1.0 - w) + target * w).astype(np.float32)
        if surf is not None:
            m = (X >= x0 + surf_inset) & (X <= x1 - surf_inset) & (Z >= z0 + surf_inset) & (Z <= z1 - surf_inset)
            self.surf[j0:j1, i0:i1][m] = surf

    def paint_rect(self, x0, z0, x1, z1, surf):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        self.surf[j0:j1, i0:i1] = surf

    def sample(self, x, z):
        fx = (np.asarray(x, dtype=np.float64) - self.ORIGIN) / self.SPACING
        fz = (np.asarray(z, dtype=np.float64) - self.ORIGIN) / self.SPACING
        ix = np.clip(np.floor(fx).astype(int), 0, self.N - 2)
        iz = np.clip(np.floor(fz).astype(int), 0, self.N - 2)
        tx = np.clip(fx - ix, 0, 1)
        tz = np.clip(fz - iz, 0, 1)
        h = self.h
        a = h[iz, ix] * (1 - tx) + h[iz, ix + 1] * tx
        b = h[iz + 1, ix] * (1 - tx) + h[iz + 1, ix + 1] * tx
        return a * (1 - tz) + b * tz

    def max_in_rect(self, x0, z0, x1, z1):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        return float(self.h[j0:j1, i0:i1].max())

    def min_in_rect(self, x0, z0, x1, z1):
        i0, i1, j0, j1 = self._cells(x0, z0, x1, z1)
        return float(self.h[j0:j1, i0:i1].min())

    def write(self, path):
        import struct
        import zlib
        HS, HO = 0.01, -64.0
        q = np.clip(np.round((self.h - HO) / HS), 0, 65535).astype("<u2")
        hz = zlib.compress(q.tobytes(), 6)
        sz = zlib.compress(self.surf.astype(np.uint8).tobytes(), 6)
        with open(path, "wb") as f:
            f.write(b"ACTR")
            f.write(struct.pack("<IIfffffIII", 2, self.N, self.SPACING, self.ORIGIN, self.ORIGIN,
                                HS, HO, 1, len(hz), len(sz)))
            f.write(struct.pack("<f", SEA_LEVEL))
            f.write(hz)
            f.write(sz)
