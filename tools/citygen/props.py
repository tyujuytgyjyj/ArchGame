"""Prop templates (small voxel objects) and their placement across the city.

Props are separate voxel objects with their own voxel size, like Teardown's
per-object volumes: vehicles and street furniture use 12.5 cm voxels so they
read well up close, trees and containers use 25 cm. Each template is stored
once; the city places thousands of instances of them.

Instance flags tell the engine how to treat each prop:
  STATIC   anchored until hit hard enough (lamps, trees, benches)
  DYNAMIC  free rigid body from the start (cars, containers, boats, bins)
  TRAFFIC  car placed in a driving lane (the engine may animate it)
  FLOATING sits on the water surface (boats)
"""

import math
import random

import numpy as np

import terrain as T
from layout import R_HIGHWAY, R_ARTERIAL, R_AVENUE, R_LOCAL, Z_DOWNTOWN, Z_URBAN, Z_COASTAL, Z_INDUSTRIAL, \
    Z_SUBURB, Z_PARK, PARK_RECT
from materials import P

FLAG_STATIC, FLAG_DYNAMIC, FLAG_TRAFFIC, FLAG_FLOATING, FLAG_PARKED = 1, 2, 4, 8, 16


class Tmpl:
    """Small voxel model built with box fills. Axes: x = length (vehicles face +x),
    y = up, z = width. `pivot` is the (x, z) voxel point placed at the instance
    position, at y = 0 (bottom centre unless a template overrides it).
    Instance yaw rotates about +y: template +x maps to world (cos yaw, 0, -sin yaw)."""

    def __init__(self, name, sx, sy, sz, vsize):
        self.name = name
        self.vsize = vsize
        self.a = np.zeros((sy, sz, sx), dtype=np.uint8)   # [y, z, x]
        self.flags = 0
        self.pivot = (sx / 2.0, sz / 2.0)                 # (x, z) in voxels, at y = 0

    def box(self, x0, y0, z0, x1, y1, z1, v):
        sy, sz, sx = self.a.shape
        x0, x1 = max(0, int(x0)), min(sx, int(x1))
        y0, y1 = max(0, int(y0)), min(sy, int(y1))
        z0, z1 = max(0, int(z0)), min(sz, int(z1))
        if x1 > x0 and y1 > y0 and z1 > z0:
            self.a[y0:y1, z0:z1, x0:x1] = v

    def ellipsoid(self, cx, cy, cz, rx, ry, rz, v, rng=None, holes=0.0):
        sy, sz, sx = self.a.shape
        Y, Z, X = np.ogrid[0:sy, 0:sz, 0:sx]
        d = ((X + 0.5 - cx) / rx) ** 2 + ((Y + 0.5 - cy) / ry) ** 2 + ((Z + 0.5 - cz) / rz) ** 2
        mask = d <= 1.0
        if rng is not None and holes > 0:
            noise = np.random.default_rng(rng.randrange(1 << 30)).random(mask.shape)
            mask &= ~((noise < holes) & (d > 0.55))
        self.a[mask] = v

    def disk_y(self, cx, cz, r, y0, y1, v):
        sy, sz, sx = self.a.shape
        Z, X = np.ogrid[0:sz, 0:sx]
        mask = ((X + 0.5 - cx) ** 2 + (Z + 0.5 - cz) ** 2) <= r * r
        for y in range(max(0, y0), min(sy, y1)):
            self.a[y][mask] = v


# ------------------------------------------------------------------ vehicles --
def make_car(name, paint, kind="sedan"):
    s = 0.125
    if kind == "sedan":
        L, Wd, H = 36, 15, 12
    elif kind == "suv":
        L, Wd, H = 38, 16, 15
    elif kind == "van":
        L, Wd, H = 42, 16, 18
    else:  # pickup
        L, Wd, H = 42, 16, 14
    t = Tmpl(name, L, H + 2, Wd, s)
    body = P[paint]
    glass = P["glass_dark"]
    tire = P["rubber_black"]
    hub = P["steel_grey_1"]
    # wheels (z = 0 and z = Wd-2 sides), radius ~3 voxels
    for wx in (6, L - 9):
        for wz in (0, Wd - 2):
            t.box(wx, 0, wz, wx + 5, 5, wz + 2, tire)
            t.box(wx + 1, 1, wz, wx + 4, 4, wz + 2, hub)
    # lower body
    t.box(1, 2, 1, L - 1, 6, Wd - 1, body)
    for wx in (6, L - 9):   # wheel arches
        t.box(wx, 2, 1, wx + 5, 4, 2, 0)
        t.box(wx, 2, Wd - 2, wx + 5, 4, Wd - 1, 0)
    if kind == "van":
        t.box(1, 6, 1, L - 1, H, Wd - 1, body)
        t.box(L - 5, 7, 2, L - 1, H - 2, Wd - 2, glass)
        t.box(6, 9, 1, L - 7, H - 3, 2, glass)
        t.box(6, 9, Wd - 2, L - 7, H - 3, Wd - 1, glass)
    elif kind == "pickup":
        t.box(L - 16, 6, 1, L - 3, H, Wd - 1, body)
        t.box(L - 4, 7, 2, L - 3, H - 1, Wd - 2, glass)
        t.box(L - 15, 8, 1, L - 5, H - 1, 2, glass)
        t.box(L - 15, 8, Wd - 2, L - 5, H - 1, Wd - 1, glass)
        t.box(1, 6, 1, L - 16, 8, 2, body)
        t.box(1, 6, Wd - 2, L - 16, 8, Wd - 1, body)
        t.box(1, 6, 1, 2, 8, Wd - 1, body)
    else:
        roof0, roof1 = (9, L - 11) if kind == "sedan" else (6, L - 9)
        t.box(roof0 - 2, 6, 1, roof1 + 3, 7, Wd - 1, body)
        t.box(roof0, 7, 2, roof1, H - 1, Wd - 2, glass)
        t.box(roof0 + 1, H - 1, 2, roof1 - 1, H, Wd - 2, body)
        for px in (roof0, roof1 - 1, (roof0 + roof1) // 2):
            t.box(px, 7, 2, px + 1, H - 1, 3, body)
            t.box(px, 7, Wd - 3, px + 1, H - 1, Wd - 2, body)
    # lights: front is +x
    t.box(L - 1, 4, 2, L, 6, 5, P["light_headlight"])
    t.box(L - 1, 4, Wd - 5, L, 6, Wd - 2, P["light_headlight"])
    t.box(0, 4, 2, 1, 6, 5, P["light_taillight"])
    t.box(0, 4, Wd - 5, 1, 6, Wd - 2, P["light_taillight"])
    t.box(L - 1, 2, 3, L, 4, Wd - 3, P["steel_dark_0"])     # grille / bumper
    if name.startswith("police"):
        t.box(L // 2 - 3, H, 3, L // 2 + 3, H + 1, Wd // 2, P["light_red_beacon"])
        t.box(L // 2 - 3, H, Wd // 2, L // 2 + 3, H + 1, Wd - 3, P["light_blue"])
        t.box(1, 4, 0, L - 1, 6, 1, P["paint_white"])
        t.box(1, 4, Wd - 1, L - 1, 6, Wd, P["paint_white"])
    if name.startswith("taxi"):
        t.box(L // 2 - 2, H, Wd // 2 - 2, L // 2 + 2, H + 2, Wd // 2 + 2, P["light_amber"])
    t.flags = FLAG_DYNAMIC
    return t


def make_bus():
    t = Tmpl("bus", 48, 13, 10, 0.25)
    body = P["paint_white"]
    for wx in (6, 36):
        for wz in (0, 9):
            t.box(wx, 0, wz, wx + 4, 4, wz + 1, P["rubber_black"])
    t.box(1, 1, 0, 47, 12, 10, body)
    t.box(1, 2, 0, 47, 4, 10, P["paint_blue"])
    t.box(3, 6, 0, 46, 10, 1, P["glass_dark"])
    t.box(3, 6, 9, 46, 10, 10, P["glass_dark"])
    t.box(47, 4, 1, 48, 10, 9, P["glass_dark"])
    t.box(47, 2, 1, 48, 3, 3, P["light_headlight"])
    t.box(47, 2, 7, 48, 3, 9, P["light_headlight"])
    t.box(40, 1, 9, 44, 10, 10, P["glass_clear"])
    t.box(8, 12, 2, 20, 13, 8, P["steel_grey_1"])
    t.flags = FLAG_DYNAMIC
    return t


def make_container(name, col):
    t = Tmpl(name, 49, 11, 10, 0.25)
    c = P[col]
    t.box(0, 0, 0, 49, 11, 10, c)
    t.box(1, 1, 1, 48, 10, 9, 0)
    for x in range(2, 48, 3):
        t.box(x, 1, 0, x + 1, 10, 1, P["steel_dark_1"])
        t.box(x, 1, 9, x + 1, 10, 10, P["steel_dark_1"])
    t.box(0, 1, 1, 1, 10, 9, P["steel_dark_0"])
    t.box(0, 2, 4, 1, 9, 5, P["steel_grey_0"])
    t.flags = FLAG_DYNAMIC
    return t


def make_yacht(name, length_m):
    v = 0.25
    L = int(length_m / v)
    Wd = max(14, L // 4)
    t = Tmpl(name, L, 26, Wd, v)
    hull = P["paint_white"]
    cz = Wd / 2
    for x in range(L):
        f = x / L
        half = cz * (0.55 + 0.45 * math.sin(min(1.0, f * 1.4 + 0.05) * math.pi * 0.5))
        if f > 0.82:
            half *= (1.0 - (f - 0.82) / 0.18 * 0.9)
        h = 6 if f < 0.9 else 6 + int((f - 0.9) * 30)
        t.box(x, 0, cz - half, x + 1, min(h, 9), cz + half, hull)
        t.box(x, 0, cz - half, x + 1, 2, cz + half, P["paint_navy"] if "paint_navy" in P else P["paint_blue"])
    t.box(2, 6, 2, int(L * 0.8), 7, Wd - 2, P["wood_light_1"])
    t.box(int(L * 0.22), 7, 3, int(L * 0.7), 12, Wd - 3, P["paint_white"])
    t.box(int(L * 0.25), 8, 2, int(L * 0.68), 11, Wd - 2, P["glass_dark"])
    t.box(int(L * 0.3), 12, 4, int(L * 0.6), 16, Wd - 4, P["paint_white"])
    t.box(int(L * 0.32), 13, 3, int(L * 0.58), 15, Wd - 3, P["glass_dark"])
    t.box(int(L * 0.45), 16, int(cz) - 1, int(L * 0.45) + 1, 24, int(cz) + 1, P["steel_grey_2"])
    t.flags = FLAG_DYNAMIC | FLAG_FLOATING
    return t


# ------------------------------------------------------------- street props --
def make_lamp():
    t = Tmpl("street_lamp", 24, 74, 4, 0.125)
    t.box(0, 0, 0, 4, 2, 4, P["concrete_mid_1"])
    t.box(1, 2, 1, 3, 72, 3, P["steel_dark_0"])
    t.box(1, 70, 1, 22, 72, 3, P["steel_dark_0"])
    t.box(16, 68, 0, 24, 70, 4, P["steel_dark_1"])
    t.box(17, 67, 1, 23, 68, 3, P["light_warm"])
    t.flags = FLAG_STATIC
    t.pivot = (2.0, 2.0)
    return t


def make_traffic_light():
    t = Tmpl("traffic_light", 30, 50, 4, 0.125)
    t.box(0, 0, 0, 4, 2, 4, P["concrete_mid_1"])
    t.box(1, 2, 1, 3, 48, 3, P["steel_dark_0"])
    t.box(1, 46, 1, 28, 48, 3, P["steel_dark_0"])
    t.box(24, 36, 0, 28, 46, 4, P["steel_dark_1"])
    t.box(25, 43, 0, 27, 45, 1, P["light_red_beacon"])
    t.box(25, 40, 0, 27, 42, 1, P["light_amber"])
    t.box(25, 37, 0, 27, 39, 1, P["light_green"])
    t.flags = FLAG_STATIC
    t.pivot = (2.0, 2.0)
    return t


def make_bench():
    t = Tmpl("bench", 14, 7, 5, 0.125)
    for x in (1, 11):
        t.box(x, 0, 1, x + 2, 3, 4, P["steel_dark_0"])
    t.box(0, 3, 0, 14, 4, 4, P["wood_light_1"])
    t.box(0, 4, 4, 14, 7, 5, P["wood_light_1"])
    t.flags = FLAG_STATIC
    return t


def make_bin():
    t = Tmpl("trash_bin", 5, 8, 5, 0.125)
    t.box(0, 0, 0, 5, 7, 5, P["plastic_green"])
    t.box(1, 1, 1, 4, 7, 4, 0)
    t.box(0, 7, 0, 5, 8, 5, P["plastic_grey"])
    t.flags = FLAG_DYNAMIC
    return t


def make_hydrant():
    t = Tmpl("hydrant", 4, 7, 4, 0.125)
    t.box(0, 0, 0, 4, 1, 4, P["steel_red"])
    t.box(1, 1, 1, 3, 6, 3, P["steel_red"])
    t.box(0, 3, 1, 4, 4, 3, P["steel_red"])
    t.box(1, 6, 1, 3, 7, 3, P["steel_yellow"])
    t.flags = FLAG_STATIC
    return t


def make_bus_stop():
    t = Tmpl("bus_stop", 28, 22, 12, 0.125)
    for x in (0, 26):
        t.box(x, 0, 0, x + 2, 22, 2, P["steel_grey_1"])
    t.box(0, 0, 0, 28, 22, 1, P["glass_clear"])
    t.box(0, 20, 0, 28, 22, 12, P["steel_grey_1"])
    t.box(4, 3, 2, 24, 4, 5, P["wood_light_1"])
    t.box(26, 8, 1, 28, 18, 2, P["light_cool"])
    t.flags = FLAG_STATIC
    return t


def make_umbrella(col):
    t = Tmpl(f"beach_umbrella_{col}", 17, 20, 17, 0.125)
    t.box(8, 0, 8, 9, 18, 9, P["wood_light_1"])
    t.disk_y(8.5, 8.5, 8.0, 17, 18, P[col])
    t.disk_y(8.5, 8.5, 5.0, 18, 19, P[col])
    t.disk_y(8.5, 8.5, 2.0, 19, 20, P[col])
    t.flags = FLAG_STATIC
    return t


def make_lounger():
    t = Tmpl("lounger", 16, 5, 6, 0.125)
    t.box(0, 0, 0, 1, 2, 6, P["plastic_white"])
    t.box(15, 0, 0, 16, 2, 6, P["plastic_white"])
    t.box(0, 2, 0, 12, 3, 6, P["plastic_white"])
    for k in range(4):
        t.box(12 + k, 3 + k // 2, 0, 13 + k, 4 + k // 2, 6, P["plastic_white"])
    t.flags = FLAG_DYNAMIC
    return t


def make_lifeguard():
    t = Tmpl("lifeguard_tower", 14, 22, 14, 0.25)
    for (x, z) in ((1, 1), (12, 1), (1, 12), (12, 12)):
        t.box(x, 0, z, x + 1, 9, z + 1, P["wood_light_1"])
    t.box(0, 9, 0, 14, 10, 14, P["wood_light_0"])
    t.box(1, 10, 1, 13, 16, 13, P["wood_painted_blue_0"])
    t.box(2, 12, 0, 12, 15, 1, 0)
    t.box(0, 16, 0, 14, 17, 14, P["paint_red"])
    t.box(6, 17, 6, 7, 22, 7, P["steel_grey_1"])
    t.box(7, 20, 6, 10, 22, 7, P["paint_red"])
    for k in range(9):
        t.box(13 - k // 2, k, 13, 14 - k // 2, k + 1, 14, P["wood_light_1"])
    t.flags = FLAG_STATIC
    return t


def make_barrier():
    t = Tmpl("jersey_barrier", 24, 7, 5, 0.125)
    t.box(0, 0, 0, 24, 2, 5, P["concrete_light_1"])
    t.box(0, 2, 1, 24, 7, 4, P["concrete_light_1"])
    t.flags = FLAG_DYNAMIC
    return t


# ----------------------------------------------------------------- trees --
def make_palm(name, h, rng):
    v = 0.25
    t = Tmpl(name, 40, h + 10, 40, v)
    cx = cz = 20
    lean = rng.uniform(-0.25, 0.25), rng.uniform(-0.25, 0.25)
    px, pz = cx, cz
    for y in range(h):
        f = y / h
        px = cx + lean[0] * f * f * h
        pz = cz + lean[1] * f * f * h
        w = 2 if y < h - 4 else 2
        t.box(int(px), y, int(pz), int(px) + w, y + 1, int(pz) + w, P["palm_trunk_0"] if y % 3 else P["palm_trunk_1"])
    top = h
    t.ellipsoid(px + 1, top + 1, pz + 1, 2.5, 2.0, 2.5, P["foliage_palm_0"])
    for k in range(8):
        a = k * math.pi / 4 + rng.uniform(-0.2, 0.2)
        for s in range(1, 15):
            fx = px + 1 + math.cos(a) * s
            fz = pz + 1 + math.sin(a) * s
            fy = top + 2 - (s * s) / 28.0
            col = P["foliage_palm_%d" % (s % 3)]
            t.box(int(fx), int(fy), int(fz), int(fx) + 1, int(fy) + 1, int(fz) + 1, col)
            if 3 < s < 12:
                ox, oz = -math.sin(a), math.cos(a)
                t.box(int(fx + ox), int(fy) - 1, int(fz + oz), int(fx + ox) + 1, int(fy), int(fz + oz) + 1, col)
                t.box(int(fx - ox), int(fy) - 1, int(fz - oz), int(fx - ox) + 1, int(fy), int(fz - oz) + 1, col)
    t.flags = FLAG_STATIC
    return t


def make_broadleaf(name, h, r, rng, bloom=False):
    v = 0.25
    sz = int(2 * r + 6)
    t = Tmpl(name, sz, h + int(r) + 4, sz, v)
    c = sz // 2
    t.box(c - 1, 0, c - 1, c + 1, h, c + 1, P["bark_1"])
    t.box(c - 1, h - 3, c, c + 4, h - 2, c + 1, P["bark_0"])
    t.box(c - 3, h - 2, c - 1, c, h - 1, c + 1, P["bark_0"])
    cols = [P["foliage_green_0"], P["foliage_green_1"], P["foliage_green_2"]]
    if bloom:
        cols.append(P["foliage_bloom_0"])
    for k in range(5):
        ox, oy, oz = rng.uniform(-r * 0.4, r * 0.4), rng.uniform(-r * 0.2, r * 0.3), rng.uniform(-r * 0.4, r * 0.4)
        t.ellipsoid(c + ox, h + oy, c + oz, r * 0.75, r * 0.55, r * 0.75, cols[k % len(cols)], rng, holes=0.25)
    t.flags = FLAG_STATIC
    return t


def make_pine(name, h, rng):
    v = 0.25
    r = h * 0.22
    sz = int(2 * r + 4)
    t = Tmpl(name, sz, h + 3, sz, v)
    c = sz // 2
    t.box(c - 1, 0, c - 1, c + 1, h, c + 1, P["bark_2"])
    y = int(h * 0.3)
    layer = 0
    while y < h + 2:
        f = (y - h * 0.3) / (h * 0.75)
        rr = max(1.2, r * (1.0 - f))
        t.ellipsoid(c, y + 1.5, c, rr, 2.2, rr, P["foliage_pine_%d" % (layer % 3)], rng, holes=0.15)
        y += 3
        layer += 1
    t.flags = FLAG_STATIC
    return t


def make_bush(name, rng):
    t = Tmpl(name, 10, 7, 10, 0.25)
    t.ellipsoid(5, 2.5, 5, 4.5, 3.0, 4.5, P["grass_hedge_1"], rng, holes=0.2)
    t.flags = FLAG_STATIC
    return t


def build_templates(seed):
    rng = random.Random(seed ^ 0x5EED)
    tl = []
    for col in ("red", "white", "black", "silver", "blue", "green", "sand", "teal"):
        tl.append(make_car(f"sedan_{col}", f"paint_{col}", "sedan"))
    for col in ("white", "black", "silver", "orange"):
        tl.append(make_car(f"suv_{col}", f"paint_{col}", "suv"))
    for col in ("white", "silver"):
        tl.append(make_car(f"van_{col}", f"paint_{col}", "van"))
    for col in ("red", "olive"):
        tl.append(make_car(f"pickup_{col}", f"paint_{col}", "pickup"))
    tl.append(make_car("police_sedan", "paint_police_navy", "sedan"))
    tl.append(make_car("taxi_sedan", "paint_yellow", "sedan"))
    tl.append(make_bus())
    for col in ("container_blue", "container_red", "container_orange", "container_green", "container_white"):
        tl.append(make_container(col.replace("container_", "container_"), col))
    tl.append(make_yacht("yacht_large", 24.0))
    tl.append(make_yacht("yacht_small", 12.0))
    tl += [make_lamp(), make_traffic_light(), make_bench(), make_bin(), make_hydrant(), make_bus_stop()]
    for col in ("fabric_red", "fabric_blue", "fabric_stripe_white", "fabric_orange"):
        tl.append(make_umbrella(col))
    tl += [make_lounger(), make_lifeguard(), make_barrier()]
    for i, h in enumerate((36, 44, 52)):
        tl.append(make_palm(f"palm_{i}", h, rng))
    for i, (h, r) in enumerate(((22, 10), (28, 13), (18, 8))):
        tl.append(make_broadleaf(f"broadleaf_{i}", h, r, rng, bloom=(i == 2)))
    for i, h in enumerate((40, 56, 70)):
        tl.append(make_pine(f"pine_{i}", h, rng))
    for i in range(2):
        tl.append(make_bush(f"bush_{i}", rng))
    names = {t.name: i for i, t in enumerate(tl)}
    return tl, names


# --------------------------------------------------------------- placement --
SC_SHELL, SC_SEAWEED, SC_PEBBLE, SC_DRIFTWOOD, SC_FLOWERS, SC_GRASS, SC_ROCK = range(7)


class Placer:
    def __init__(self, lay, hm, names, seed, area=None):
        self.lay, self.hm, self.names = lay, hm, names
        self.rng = random.Random(seed ^ 0xBEEF)
        self.inst = []      # (tid, flags, x, y, z, yaw, seed)
        self.scatter = []   # (type, x, y, z, yaw, scale)
        self.area = area
        self._occ = np.zeros((8192, 8192), dtype=bool)   # 1 m occupancy grid, index = metres + 4096

    def _ok(self, x, z, r):
        if self.area is not None:
            a = self.area
            if not (a[0] <= x <= a[2] and a[1] <= z <= a[3]):
                return False
        i0, i1 = int(math.floor(x - r)) + 4096, int(math.floor(x + r)) + 4097
        j0, j1 = int(math.floor(z - r)) + 4096, int(math.floor(z + r)) + 4097
        if i0 < 0 or j0 < 0 or i1 > 8192 or j1 > 8192:
            return False
        cell = self._occ[j0:j1, i0:i1]
        if cell.any():
            return False
        cell[:] = True
        return True

    def add(self, name, flags, x, y, z, yaw, r=1.0, check=True):
        if check and not self._ok(x, z, r):
            return False
        self.inst.append((self.names[name], flags, float(x), float(y), float(z), float(yaw), self.rng.randrange(1 << 30)))
        return True

    def mark_buildings(self):
        for b in self.lay.buildings:
            i0, i1 = int(math.floor(b.x0)) + 4096, int(math.ceil(b.x1)) + 4096
            j0, j1 = int(math.floor(b.z0)) + 4096, int(math.ceil(b.z1)) + 4096
            self._occ[max(0, j0):max(0, j1), max(0, i0):max(0, i1)] = True

    def place_all(self):
        self.mark_buildings()
        self.streets()
        self.parks_and_green()
        self.forests()
        self.beach()
        self.marina_and_port()
        return len(self.inst), len(self.scatter)

    def _near_intersection(self, r, a, margin=16.0):
        for it in self._ix_by_road.get(r.id, ()):
            if abs(a - it) < margin:
                return True
        return False

    def streets(self):
        rng = self.rng
        lay = self.lay
        self._ix_by_road = {}
        for (x, y, z, sx, sz, ra, rb) in lay.intersections:
            self._ix_by_road.setdefault(ra, []).append(x)
            self._ix_by_road.setdefault(rb, []).append(z)
        cars = [n for n in self.names if n.startswith(("sedan_", "suv_", "van_", "pickup_"))]
        for r in lay.roads:
            if r.kind > R_LOCAL:
                continue
            hw = r.width * 0.5
            urban = True
            lamp_step = 34.0 if r.kind != R_LOCAL else 38.0
            pts = r.pts
            if len(pts) < 2:
                continue
            a0 = pts[0][0] if r.axis == "x" else pts[0][2]
            a1 = pts[-1][0] if r.axis == "x" else pts[-1][2]

            def at(a, off):
                if r.axis == "x":
                    x, z = a, r.c + off
                else:
                    x, z = r.c + off, a
                return x, z

            def bridge_at(a):
                i = int(round((a - a0) / 4.0))
                i = max(0, min(len(pts) - 1, i))
                return pts[i][3]

            prof_a = np.array([(q[0] if r.axis == "x" else q[2]) for q in pts])
            prof_y = np.array([q[1] for q in pts])

            def road_y(x, z):
                """Surface height for a prop: deck height on bridges, else the final terrain
                (road corridors and intersections are already flattened into it)."""
                a = x if r.axis == "x" else z
                if bridge_at(a):
                    return float(np.interp(a, prof_a, prof_y))
                return float(self.hm.sample(x, z))

            yaw_along = 0.0 if r.axis == "x" else math.pi * 0.5
            a = a0 + 8.0
            side = 1
            while a < a1 - 8.0:
                if not bridge_at(a):
                    off = side * (hw + 0.6)
                    x, z = at(a, off)
                    self.add("street_lamp", FLAG_STATIC, x, road_y(x, z) + 0.15, z,
                             yaw_along + (math.pi * 0.5 if side > 0 else -math.pi * 0.5), r=0.8)
                side = -side
                a += lamp_step
            zone_mid = None
            # sidewalk trees, benches, bins, hydrants
            if r.sidewalk >= 2.4:
                a = a0 + 15.0
                while a < a1 - 15.0:
                    if bridge_at(a) or self._near_intersection(r, a, 14.0):
                        a += 15.0
                        continue
                    for s in (-1, 1):
                        off = s * (hw + r.sidewalk - 1.0)
                        x, z = at(a + rng.uniform(-2, 2), off)
                        h = float(T.height(x, z))
                        coastal = z > 1350.0
                        if rng.random() < 0.55:
                            tree = ("palm_%d" % rng.randrange(3)) if coastal else ("broadleaf_%d" % rng.randrange(3))
                            self.add(tree, FLAG_STATIC, x, road_y(x, z) + 0.15, z, rng.uniform(0, 6.28), r=1.2)
                        elif rng.random() < 0.25:
                            self.add(rng.choice(("bench", "trash_bin", "hydrant")),
                                     FLAG_STATIC, x, road_y(x, z) + 0.15, z,
                                     yaw_along + (0 if s > 0 else math.pi), r=0.8)
                    a += rng.uniform(13.0, 19.0)
            # parked cars (local / avenue), traffic cars (arterial / highway)
            if r.kind in (R_LOCAL, R_AVENUE):
                a = a0 + 12.0
                while a < a1 - 12.0:
                    if not bridge_at(a) and not self._near_intersection(r, a, 18.0) and rng.random() < 0.32:
                        s = rng.choice((-1, 1))
                        off = s * (hw - 1.3)
                        x, z = at(a, off)
                        yaw = yaw_along + (0.0 if s > 0 else math.pi)
                        self.add(rng.choice(cars), FLAG_DYNAMIC | FLAG_PARKED, x, road_y(x, z) + 0.02, z, yaw,
                                 r=2.0, check=True)
                    a += rng.uniform(6.5, 9.0)
            else:
                lanes = 2 if r.kind == R_ARTERIAL else 3
                a = a0 + 20.0
                while a < a1 - 20.0:
                    if not self._near_intersection(r, a, 20.0) and rng.random() < 0.18:
                        s = rng.choice((-1, 1))
                        lane = rng.randrange(lanes)
                        off = s * (2.0 + lane * 3.4)
                        x, z = at(a, off)
                        yaw = yaw_along + (0.0 if s > 0 else math.pi)
                        name = rng.choice(cars + ["taxi_sedan", "bus", "police_sedan"] if rng.random() < 0.08 else cars)
                        self.add(name, FLAG_DYNAMIC | FLAG_TRAFFIC, x, road_y(x, z) + 0.02, z, yaw, r=2.5)
                    a += rng.uniform(14.0, 30.0)
            # bus stops on arterials
            if r.kind == R_ARTERIAL:
                a = a0 + 120.0
                while a < a1 - 60.0:
                    if not bridge_at(a) and not self._near_intersection(r, a, 30.0):
                        x, z = at(a, hw + r.sidewalk - 1.6)
                        self.add("bus_stop", FLAG_STATIC, x, road_y(x, z) + 0.15, z, yaw_along, r=2.0)
                    a += 420.0
        # traffic lights at arterial / highway crossings
        for (x, y, z, sx, sz, ra, rb) in lay.intersections:
            kinds = (lay.roads[ra].kind, lay.roads[rb].kind)
            if min(kinds) <= R_AVENUE:
                for (dx, dz, yaw) in ((1, 1, math.pi), (-1, -1, 0.0)):
                    tx, tz = x + dx * (sx * 0.5 + 0.5), z + dz * (sz * 0.5 + 0.5)
                    self.add("traffic_light", FLAG_STATIC, tx, float(self.hm.sample(tx, tz)) + 0.15, tz, yaw,
                             r=0.6, check=False)

    def parks_and_green(self):
        rng = self.rng
        for (x0, z0, x1, z1, zone) in self.lay.green:
            area = (x1 - x0) * (z1 - z0)
            if zone == Z_INDUSTRIAL:
                continue
            n = int(area / (90.0 if zone == Z_PARK else 160.0))
            for _ in range(n):
                x, z = rng.uniform(x0 + 2, x1 - 2), rng.uniform(z0 + 2, z1 - 2)
                h = float(self.hm.sample(x, z))
                if h < 0.5:
                    continue
                r = rng.random()
                if r < 0.65:
                    name = "broadleaf_%d" % rng.randrange(3) if z < 1350 else "palm_%d" % rng.randrange(3)
                elif r < 0.85:
                    name = "bush_%d" % rng.randrange(2)
                else:
                    name = "bench"
                self.add(name, FLAG_STATIC, x, h, z, rng.uniform(0, 6.28), r=1.5)
            for _ in range(int(area / 60.0)):
                x, z = rng.uniform(x0, x1), rng.uniform(z0, z1)
                if self.area is not None and not (self.area[0] <= x <= self.area[2] and self.area[1] <= z <= self.area[3]):
                    continue
                self.scatter.append((SC_FLOWERS if rng.random() < 0.3 else SC_GRASS, x, float(self.hm.sample(x, z)), z,
                                     rng.uniform(0, 6.28), rng.uniform(0.7, 1.4)))

    def forests(self):
        rng = self.rng
        hm = self.hm
        step = 16
        n = hm.N
        for j in range(0, n, step):
            for i in range(0, n, step):
                s = hm.surf[j, i]
                if s not in (T.SURF_FOREST, T.SURF_GRASS, T.SURF_DIRT, T.SURF_SCRUB):
                    continue
                x = hm.ORIGIN + i * hm.SPACING + rng.uniform(-14, 14)
                z = hm.ORIGIN + j * hm.SPACING + rng.uniform(-14, 14)
                h = float(hm.sample(x, z))
                if h < 1.5:
                    continue
                inside_city = -3400 < x < 3400 and -2700 < z < 2450
                p = {T.SURF_FOREST: 0.85, T.SURF_GRASS: 0.10 if inside_city else 0.25,
                     T.SURF_DIRT: 0.15, T.SURF_SCRUB: 0.3}[int(s)]
                if rng.random() > p:
                    continue
                if s == T.SURF_SCRUB or (z > 1500 and h < 20):
                    name = "palm_%d" % rng.randrange(3)
                elif h > 45:
                    name = "pine_%d" % rng.randrange(3)
                else:
                    name = ("broadleaf_%d" % rng.randrange(3)) if rng.random() < 0.6 else ("pine_%d" % rng.randrange(3))
                self.add(name, FLAG_STATIC, x, h - 0.2, z, rng.uniform(0, 6.28), r=2.0)
                if rng.random() < 0.25:
                    self.scatter.append((SC_ROCK, x + rng.uniform(-6, 6), h, z + rng.uniform(-6, 6),
                                         rng.uniform(0, 6.28), rng.uniform(0.6, 2.5)))

    def beach(self):
        rng = self.rng
        hm = self.hm
        cols = ("beach_umbrella_fabric_red", "beach_umbrella_fabric_blue", "beach_umbrella_fabric_stripe_white",
                "beach_umbrella_fabric_orange")
        for x in np.arange(-3900.0, 3900.0, 3.0):
            zs = np.arange(1700.0, 2700.0, 2.0)
            h = hm.sample(np.full_like(zs, x), zs)
            sea = np.nonzero(h < 0.0)[0]
            if len(sea) == 0:
                continue
            k = sea[0]
            if k < 5:
                continue
            shore_z = float(zs[k])
            if T.is_river(x, shore_z, 30.0) or (-2560 < x < -1990):
                continue
            # waterline debris
            for _ in range(2):
                z = shore_z - rng.uniform(0.0, 22.0)
                hh = float(hm.sample(x, z))
                if hh > 0.0:
                    t = rng.choices((SC_SHELL, SC_SEAWEED, SC_PEBBLE, SC_DRIFTWOOD), (5, 4, 3, 0.4))[0]
                    self.scatter.append((t, x + rng.uniform(-1.5, 1.5), hh, z, rng.uniform(0, 6.28), rng.uniform(0.6, 1.5)))
            # umbrella groups and loungers on dry sand
            if rng.random() < 0.035:
                z = shore_z - rng.uniform(25.0, 55.0)
                hh = float(hm.sample(x, z))
                if 0.4 < hh < 6.0:
                    if self.add(rng.choice(cols), FLAG_STATIC, x, hh, z, 0.0, r=1.5):
                        self.add("lounger", FLAG_DYNAMIC, x + 1.2, hh, z + 1.5, math.pi * 0.5, r=0.6, check=False)
                        self.add("lounger", FLAG_DYNAMIC, x - 1.2, hh, z + 1.5, math.pi * 0.5, r=0.6, check=False)
            if abs((x + 3900.0) % 420.0) < 2.9:
                z = shore_z - 32.0
                hh = float(hm.sample(x, z))
                if hh > 0.3:
                    self.add("lifeguard_tower", FLAG_STATIC, x, hh, z, math.pi, r=3.0)

    def marina_and_port(self):
        rng = self.rng
        for b in self.lay.buildings:
            if b.kind == "pier":
                cx = (b.x0 + b.x1) * 0.5
                for z in np.arange(b.z0 + 30.0, b.z1 - 10.0, 22.0):
                    for s in (-1, 1):
                        if rng.random() < 0.8:
                            name = "yacht_large" if rng.random() < 0.4 else "yacht_small"
                            off = 13.0 if name == "yacht_large" else 9.0
                            self.add(name, FLAG_DYNAMIC | FLAG_FLOATING, cx + s * off, 0.0, float(z),
                                     math.pi * 0.5 + rng.uniform(-0.05, 0.05), r=1.0, check=False)
        conts = [n for n in self.names if n.startswith("container_")]
        for (x0, z0, x1, z1, zone) in self.lay.green:
            if zone != Z_INDUSTRIAL or (x1 - x0) < 20 or (z1 - z0) < 14:
                continue
            for x in np.arange(x0 + 4.0, x1 - 14.0, 13.5):
                for z in np.arange(z0 + 3.0, z1 - 4.0, 3.2):
                    if rng.random() < 0.7:
                        h = float(self.hm.sample(x + 6, z))
                        stacks = rng.randint(1, 3)
                        if not self._ok(x + 6.0, z + 1.2, 1.0):
                            continue
                        for s in range(stacks):
                            self.add(rng.choice(conts), FLAG_DYNAMIC, x + 6.1, h + s * 2.75, z + 1.25, 0.0,
                                     check=False)
