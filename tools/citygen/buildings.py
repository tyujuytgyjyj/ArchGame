"""Procedural building archetypes, expressed as ordered voxel box operations.

Each archetype builds in a *canonical frame*:
    u = along the street frontage (0..W), v = depth away from the street (0..D),
    y = up, with y = 0 at the foundation bottom and y = G at the ground-floor level.
Boxes are half-open integer voxel ranges [u0,u1) x [y0,y1) x [v0,v1) with a palette
value; later boxes overwrite earlier ones and value 0 carves air (door openings,
stair holes). `Builder.finish()` rotates the canonical frame onto the lot (the
street side may face -z, +z, -x or +x) and returns ops in building-local voxel
coordinates whose origin is the footprint's min corner at the foundation bottom.

Structural rules that the destruction engine relies on:
  * every load path ends in FOUNDATION voxels (perimeter footing + column pads),
  * columns and slabs are reinforced concrete (or steel in steel frames),
  * walls, glass and partitions are non-structural and much weaker,
  * stairs and elevator cores are reinforced concrete and run the full height.
"""

import math
import random

import numpy as np

from materials import P, shade, family

V = 0.25
SUB_SCALE = 2  # 0.25 m archetype grid -> 0.125 m (12.5 cm) world voxels


def m(x):
    return int(round(x / V))


class Builder:
    def __init__(self, spec):
        self.spec = spec
        self.Wx = m(spec.x1 - spec.x0)
        self.Dz = m(spec.z1 - spec.z0)
        self.front = spec.front
        if self.front in ("-z", "+z"):
            self.W, self.D = self.Wx, self.Dz
        else:
            self.W, self.D = self.Dz, self.Wx
        self.G = m(spec.base_y - spec.found_y)
        self.rng = random.Random(spec.seed)
        self.ops = []
        self.lod = []   # (u0,y0,v0,u1,y1,v1, palette, glass_pct)
        self.floors = 0
        self.top = self.G

    # ---------------------------------------------------------- primitives --
    def box(self, u0, y0, v0, u1, y1, v1, val):
        if u1 > u0 and y1 > y0 and v1 > v0:
            self.ops.append((int(u0), int(y0), int(v0), int(u1), int(y1), int(v1), int(val)))

    def ring(self, rect, y0, y1, t, val):
        u0, v0, u1, v1 = rect
        self.box(u0, y0, v0, u1, y1, v0 + t, val)
        self.box(u0, y0, v1 - t, u1, y1, v1, val)
        self.box(u0, y0, v0 + t, u0 + t, y1, v1 - t, val)
        self.box(u1 - t, y0, v0 + t, u1, y1, v1 - t, val)

    def face_len(self, face, rect):
        u0, v0, u1, v1 = rect
        return (u0, u1) if face in "FB" else (v0, v1)

    def face_box(self, face, rect, a0, a1, y0, y1, val, t=1, out=0):
        """Box on one face of rect. a = coordinate along the face, t = thickness
        measured inward from (plane + out). out > 0 protrudes outside the rect."""
        u0, v0, u1, v1 = rect
        if face == "F":
            self.box(a0, y0, v0 - out, a1, y1, v0 - out + t, val)
        elif face == "B":
            self.box(a0, y0, v1 + out - t, a1, y1, v1 + out, val)
        elif face == "L":
            self.box(u0 - out, y0, a0, u0 - out + t, y1, a1, val)
        else:
            self.box(u1 + out - t, y0, a0, u1 + out, y1, a1, val)

    def slab(self, rect, y, val):
        """Floor slab whose top surface is at y."""
        u0, v0, u1, v1 = rect
        self.box(u0, y - 1, v0, u1, y, v1, val)

    def cylinder(self, cu, cv, r, y0, y1, val, hollow=False, t=1):
        r2 = r * r
        ri2 = (r - t) * (r - t)
        for dv in range(-int(r), int(r) + 1):
            vv = dv + 0.5
            if vv * vv > r2:
                continue
            half = int(math.sqrt(r2 - vv * vv))
            if half <= 0:
                continue
            if not hollow or vv * vv >= ri2:
                self.box(cu - half, y0, cv + dv, cu + half, y1, cv + dv + 1, val)
            else:
                inner = int(math.sqrt(ri2 - vv * vv))
                self.box(cu - half, y0, cv + dv, cu - inner, y1, cv + dv + 1, val)
                self.box(cu + inner, y0, cv + dv, cu + half, y1, cv + dv + 1, val)

    def line(self, p0, p1, val, thick=1):
        """3D voxel line (cables, braces)."""
        (u0, y0, v0), (u1, y1, v1) = p0, p1
        n = int(max(abs(u1 - u0), abs(y1 - y0), abs(v1 - v0))) + 1
        last = None
        for i in range(n):
            t = i / max(1, n - 1)
            p = (int(round(u0 + (u1 - u0) * t)), int(round(y0 + (y1 - y0) * t)), int(round(v0 + (v1 - v0) * t)))
            if p != last:
                self.box(p[0], p[1], p[2], p[0] + thick, p[1] + thick, p[2] + thick, val)
                last = p

    def lodbox(self, u0, y0, v0, u1, y1, v1, pal, glass=0.0):
        self.lod.append((u0, y0, v0, u1, y1, v1, pal, int(max(0, min(100, glass * 100)))))

    # ---------------------------------------------------------- finishing --
    def finish(self):
        a = np.asarray(self.ops, dtype=np.int32).reshape(-1, 7)
        lod = np.asarray([l[:6] for l in self.lod], dtype=np.int32).reshape(-1, 6)
        a[:, :6] = self._xf(a[:, :6]) * SUB_SCALE
        if len(lod):
            lod = self._xf(lod) * SUB_SCALE
        lod_full = [tuple(int(x) for x in lod[i]) + self.lod[i][6:] for i in range(len(self.lod))]
        return a, lod_full

    def _xf(self, b):
        u0, y0, v0, u1, y1, v1 = (b[:, i].copy() for i in range(6))
        Wx, Dz = self.Wx, self.Dz
        f = self.front
        if f == "-z":
            x0, x1, z0, z1 = u0, u1, v0, v1
        elif f == "+z":
            x0, x1, z0, z1 = Wx - u1, Wx - u0, Dz - v1, Dz - v0
        elif f == "-x":
            x0, x1, z0, z1 = v0, v1, Dz - u1, Dz - u0
        else:
            x0, x1, z0, z1 = Wx - v1, Wx - v0, u0, u1
        return np.stack([x0, y0, z0, x1, y1, z1], axis=1).astype(np.int32)


# =========================================================== shared pieces ==
def foundation(b, rect, cols, wall_t=2):
    """Perimeter footing + column pads down to the foundation bottom, ground slab on top.
    The bottom two layers are FOUNDATION material: the static anchors for collapse."""
    G = b.G
    fnd = P["foundation_0"]
    cd = P["concrete_dark_1"]
    b.ring(rect, 0, G - 1, wall_t, cd)
    for (cu, cv) in cols:
        b.box(cu - 1, 0, cv - 1, cu + 3, G - 1, cv + 3, cd)
    b.ring(rect, 0, min(2, G - 1), wall_t, fnd)
    for (cu, cv) in cols:
        b.box(cu - 1, 0, cv - 1, cu + 3, min(2, G - 1), cv + 3, fnd)
    b.slab(rect, G, P["rebar_concrete_0"])


def column_grid(rect, spacing, inset=1):
    u0, v0, u1, v1 = rect
    us = list(range(u0 + inset, u1 - inset - 1, spacing)) + [u1 - inset - 2]
    vs = list(range(v0 + inset, v1 - inset - 1, spacing)) + [v1 - inset - 2]
    us = sorted(set(us))
    vs = sorted(set(vs))
    return [(u, v) for u in us for v in vs]


def columns(b, cols, y0, y1, val, size=2):
    for (cu, cv) in cols:
        b.box(cu, y0, cv, cu + size, y1, cv + size, val)


def stairs(b, su, sv, y0, FH, val, lane=5):
    """Switchback stair: flight 1 climbs +v on lane [su, su+lane), landing at the far end,
    flight 2 climbs back -v on [su+lane, su+2*lane). Full headroom carved above BOTH flights and landing."""
    lane = max(5, int(lane))
    half = FH // 2
    # Clear full vertical stairwell volume first so ceilings/slabs never block the climber
    b.box(su, y0, sv, su + 2 * lane, y0 + FH + 2, sv + half + 5, 0)
    # Flight 1 climbing +v
    for k in range(half):
        b.box(su, y0, sv + k, su + lane, y0 + k + 1, sv + k + 1, val)
    # Mid landing connecting flight 1 to flight 2
    b.box(su, y0, sv + half, su + 2 * lane, y0 + half, sv + half + 4, val)
    # Flight 2 climbing -v up to y0 + FH
    for k in range(FH - half):
        vv = sv + half - 1 - k
        b.box(su + lane, y0, vv, su + 2 * lane, y0 + half + k + 1, vv + 1, val)
    # Ensure ceiling slab opening stays clear above BOTH flights and landing
    b.box(su, y0 + FH - 2, sv, su + 2 * lane, y0 + FH + 2, sv + half + 4, 0)


def core(b, crect, y0, FH, val, door_face="F", stair=True):
    """Reinforced elevator/stair core walls for one storey, walkable door opening, stairs."""
    b.ring(crect, y0, y0 + FH - 1, 1, val)
    u0, v0, u1, v1 = crect
    mid = (u0 + u1) // 2
    dh = min(FH - 1, 16)
    hw = min(4, max(2, (u1 - u0) // 2 - 1))
    b.face_box(door_face, crect, mid - hw, mid + hw, y0, y0 + dh, 0)
    if stair and (v1 - v0) >= FH + 6 and (u1 - u0) >= 12:
        avail_lane = max(5, ((u1 - u0) - 2) // 2)
        stairs(b, u0 + 1, v0 + 1, y0, FH, val, lane=avail_lane)


def partitions(b, rect, crect, y0, FH, val):
    """Plaster walls splitting a floor plate into four zones around the core, with doors."""
    u0, v0, u1, v1 = rect
    cu0, cv0, cu1, cv1 = crect
    cu = (cu0 + cu1) // 2
    cv = (cv0 + cv1) // 2
    rng = b.rng
    yt = y0 + FH - 1
    walls = [(cu, v0 + 1, cu + 1, cv0, "v"), (cu, cv1, cu + 1, v1 - 1, "v"),
             (u0 + 1, cv, cu0, cv + 1, "u"), (cu1, cv, u1 - 1, cv + 1, "u")]
    for (a0, b0, a1, b1, d) in walls:
        if a1 - a0 < 1 or b1 - b0 < 1:
            continue
        b.box(a0, y0, b0, a1, yt, b1, val)
        if d == "v" and b1 - b0 > 8:
            dv = rng.randint(b0 + 2, b1 - 6)
            b.box(a0, y0, dv, a1, y0 + min(FH - 1, 16), min(b1, dv + 8), 0)
        elif d == "u" and a1 - a0 > 8:
            du = rng.randint(a0 + 2, a1 - 6)
            b.box(du, y0, b0, min(a1, du + 8), y0 + min(FH - 1, 16), b1, 0)


def punched_windows(b, rect, faces, y0, bay, ww, wh, sill_h, glass, lit=None, lit_p=0.0,
                    sill=None, skip_ends=2):
    rng = b.rng
    for face in faces:
        a0, a1 = b.face_len(face, rect)
        L = a1 - a0
        n = max(1, L // bay)
        bw = L / n
        for i in range(n):
            s = int(a0 + i * bw + (bw - ww) / 2)
            if s < a0 + skip_ends or s + ww > a1 - skip_ends:
                continue
            g = lit if (lit is not None and rng.random() < lit_p) else glass
            b.face_box(face, rect, s, s + ww, y0 + sill_h, y0 + sill_h + wh, g)
            if sill is not None:
                b.face_box(face, rect, s - 1, s + ww + 1, y0 + sill_h - 1, y0 + sill_h, sill, t=1, out=1)


def balcony(b, rect, face, a0, a1, y, slab_val, rail_val, depth=6, glass_rail=False):
    """Cantilevered balcony slab with railing on the given face, floor surface at y."""
    b.face_box(face, rect, a0, a1, y - 1, y, slab_val, t=depth, out=depth)
    rail = P["glass_clear"] if glass_rail else rail_val
    b.face_box(face, rect, a0, a1, y, y + 4, rail, t=1, out=depth)
    if not glass_rail:
        b.face_box(face, rect, a0, a1, y, y + 3, 0, t=1, out=depth)          # open between posts
        for p in range(a0, a1, 3):
            b.face_box(face, rect, p, p + 1, y, y + 3, rail_val, t=1, out=depth)
        b.face_box(face, rect, a1 - 1, a1, y, y + 3, rail_val, t=1, out=depth)
    # side rails
    if face in "FB":
        for a in (a0, a1 - 1):
            if face == "F":
                b.box(a, y, rect[1] - depth, a + 1, y + 4, rect[1], rail)
            else:
                b.box(a, y, rect[3], a + 1, y + 4, rect[3] + depth, rail)
    else:
        for a in (a0, a1 - 1):
            if face == "L":
                b.box(rect[0] - depth, y, a, rect[0], y + 4, a + 1, rail)
            else:
                b.box(rect[2], y, a, rect[2] + depth, y + 4, a + 1, rail)


def ac_unit(b, u, v, y):
    b.box(u, y, v, u + 8, y + 5, v + 6, P["steel_grey_1"])
    b.box(u + 1, y + 5, v + 1, u + 4, y + 6, v + 5, P["steel_dark_0"])
    b.box(u + 4, y + 5, v + 1, u + 7, y + 6, v + 5, P["steel_dark_0"])
    b.box(u + 1, y + 5, v + 2, u + 3, y + 6, v + 4, P["rubber_black"])
    b.box(u + 5, y + 5, v + 2, u + 7, y + 6, v + 4, P["rubber_black"])


def water_tank(b, u, v, y):
    for (du, dv) in ((0, 0), (8, 0), (0, 8), (8, 8)):
        b.box(u + du, y, v + dv, u + du + 1, y + 8, v + dv + 1, P["steel_rust_1"])
    b.box(u, y + 8, v, u + 9, y + 9, v + 9, P["steel_rust_0"])
    b.cylinder(u + 4, v + 4, 4.6, y + 9, y + 20, P["wood_dark_1"])
    b.cylinder(u + 4, v + 4, 3.2, y + 20, y + 22, P["wood_dark_0"])


def antenna(b, u, v, y, h):
    b.box(u, y, v, u + 1, y + h, v + 1, P["steel_grey_2"])
    for k in range(4, h - 2, 6):
        b.box(u - 2, y + k, v, u + 3, y + k + 1, v + 1, P["steel_grey_2"])
    b.box(u, y + h, v, u + 1, y + h + 1, v + 1, P["light_red_beacon"])


def solar_row(b, u0, u1, v, y):
    b.box(u0, y, v, u1, y + 2, v + 1, P["steel_grey_0"])
    b.box(u0, y + 1, v + 1, u1, y + 2, v + 6, P["glass_dark"])


def roof_features(b, rect, y, style, rng, parapet_val, kind="generic", core_rect=None):
    """Parapet + rooftop equipment. y = roof surface."""
    u0, v0, u1, v1 = rect
    W, D = u1 - u0, v1 - v0
    b.ring(rect, y, y + 4, 1, parapet_val)
    if core_rect is not None:
        cu0, cv0, cu1, cv1 = core_rect
        b.ring(core_rect, y, y + 12, 1, P["concrete_mid_1"])
        b.box(cu0, y + 12, cv0, cu1, y + 13, cv1, P["concrete_mid_2"])
        b.face_box("F", core_rect, (cu0 + cu1) // 2 - 4, (cu0 + cu1) // 2 + 4, y, y + 11, 0)
    n_ac = max(1, (W * D) // 900)
    placed = 0
    tries = 0
    taken = [core_rect] if core_rect else []
    while placed < n_ac and tries < 40 and W > 14 and D > 12:
        tries += 1
        u = rng.randint(u0 + 3, max(u0 + 3, u1 - 12))
        v = rng.randint(v0 + 3, max(v0 + 3, v1 - 10))
        r = (u - 1, v - 1, u + 9, v + 7)
        if any(t and not (r[2] <= t[0] or t[2] <= r[0] or r[3] <= t[1] or t[3] <= r[1]) for t in taken):
            continue
        ac_unit(b, u, v, y)
        taken.append(r)
        placed += 1
    if W > 30 and D > 30 and rng.random() < 0.55:
        for _ in range(10):
            u = rng.randint(u0 + 3, u1 - 13)
            v = rng.randint(v0 + 3, v1 - 13)
            r = (u - 1, v - 1, u + 11, v + 11)
            if not any(t and not (r[2] <= t[0] or t[2] <= r[0] or r[3] <= t[1] or t[3] <= r[1]) for t in taken):
                water_tank(b, u, v, y)
                taken.append(r)
                break
    if rng.random() < 0.5:
        antenna(b, u1 - 4, v1 - 4, y, rng.randint(14, 40))
    if style == "solar" and W > 24:
        for v in range(v0 + 4, v1 - 8, 9):
            solar_row(b, u0 + 4, u1 - 4, v, y)


def roof_garden(b, rect, y, rng):
    u0, v0, u1, v1 = rect
    b.box(u0 + 2, y, v0 + 2, u1 - 2, y + 1, v1 - 2, P["soil_0"])
    for _ in range(max(2, (u1 - u0) * (v1 - v0) // 300)):
        u = rng.randint(u0 + 3, max(u0 + 3, u1 - 7))
        v = rng.randint(v0 + 3, max(v0 + 3, v1 - 7))
        b.box(u, y + 1, v, u + 4, y + 3, v + 4, shade("grass_hedge", rng))


def roof_pool(b, rect, y, rng):
    u0, v0, u1, v1 = rect
    W, D = u1 - u0, v1 - v0
    pu0, pv0 = u0 + W // 4, v0 + D // 4
    pu1, pv1 = u1 - W // 4, v1 - D // 3
    if pu1 - pu0 < 12 or pv1 - pv0 < 8:
        return
    b.box(pu0 - 2, y, pv0 - 2, pu1 + 2, y + 1, pv1 + 2, P["wood_light_1"])
    b.ring((pu0, pv0, pu1, pv1), y, y + 4, 1, P["tile_white_0"])
    b.box(pu0 + 1, y, pv0 + 1, pu1 - 1, y + 3, pv1 - 1, P["water_pool"])
    for k in range(3):
        b.box(pu0 + 2 + k * 6, y + 1, pv1 + 3, pu0 + 6 + k * 6, y + 2, pv1 + 9, P["plastic_white"])


# =========================================================== archetypes ====
TOWER_GLASS = ["glass_blue", "glass_teal", "glass_dark", "glass_bronze", "glass_clear"]
MULLION = ["steel_dark_0", "steel_grey_1", "steel_white", "steel_dark_2"]


def tower(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    FH = 16
    H = m(b.spec.params["height"])
    nfl = max(12, H // FH)
    glass = P[rng.choice(TOWER_GLASS)]
    mull = P[rng.choice(MULLION)]
    span = P[rng.choice(["steel_dark_1", "granite_dark_0", "steel_grey_0", "concrete_light_1"])]
    rebar = P["rebar_concrete_0"]
    rect0 = (0, 0, W, D)
    cols0 = column_grid(rect0, 32, inset=2)
    foundation(b, rect0, cols0)
    # setback plan
    segs = [(0, nfl, 0)]
    style = rng.random()
    if style < 0.45:
        f1 = int(nfl * rng.uniform(0.55, 0.7))
        i1 = max(4, int(min(W, D) * rng.uniform(0.10, 0.16)))
        segs = [(0, f1, 0), (f1, nfl, i1)]
        if style < 0.2:
            f2 = int(nfl * rng.uniform(0.82, 0.9))
            segs = [(0, f1, 0), (f1, f2, i1), (f2, nfl, i1 * 2)]
    lit = [P["glass_lit_cool"], P["glass_lit_warm"]]
    prev = rect0
    for (fa, fb, inset) in segs:
        rect = (inset, inset, W - inset, D - inset)
        u0, v0, u1, v1 = rect
        ya = G + fa * FH
        yb = G + fb * FH
        cw, cd = max(18, int((u1 - u0) * 0.3)), max(24, int((v1 - v0) * 0.3))
        crect = ((u0 + u1 - cw) // 2, (v0 + v1 - cd) // 2, (u0 + u1 + cw) // 2, (v0 + v1 + cd) // 2)
        cols = [c for c in column_grid(rect, 32, inset=2)
                if not (crect[0] - 3 <= c[0] <= crect[2] + 1 and crect[1] - 3 <= c[1] <= crect[3] + 1)]
        columns(b, cols, ya, yb, rebar)
        b.ring(rect, ya, yb, 1, glass)
        for face in "FBLR":
            a0, a1 = b.face_len(face, rect)
            for a in range(a0, a1, 6):
                b.face_box(face, rect, a, a + 1, ya, yb, mull, t=1, out=1)
            b.face_box(face, rect, a1 - 1, a1, ya, yb, mull, t=1, out=1)
        b.lodbox(u0, ya, v0, u1, yb, v1, glass, 0.85)
        for f in range(fa, fb):
            y = G + f * FH
            if f > 0:
                b.slab(prev if f == fa else rect, y, rebar)
            b.ring(rect, y + FH - 3, y + FH - 1, 1, span)
            if f == 0:
                # double-height glass lobby with entrance canopy
                b.face_box("F", rect, u0 + 4, u1 - 4, y, y + FH - 3, P["glass_clear"])
                mid = (u0 + u1) // 2
                b.face_box("F", rect, mid - 10, mid + 10, y + 12, y + 13, P["steel_dark_0"], t=10, out=10)
                b.face_box("F", rect, mid - 3, mid + 3, y, y + 10, 0)
            else:
                for face in "FBLR":
                    a0, a1 = b.face_len(face, rect)
                    a = a0 + 2
                    while a < a1 - 8:
                        g = rng.randint(6, 18)
                        if rng.random() < 0.33:
                            b.face_box(face, rect, a, min(a1 - 2, a + g), y + 1, y + FH - 4, rng.choice(lit))
                        a += g + rng.randint(2, 10)
            core(b, crect, y, FH, rebar)
            if f > 0:
                partitions(b, rect, crect, y, FH, P["plaster_white_1"])
        prev = rect
    rect = prev
    ytop = G + nfl * FH
    b.slab(rect, ytop, rebar)
    u0, v0, u1, v1 = rect
    cw, cd = max(18, int((u1 - u0) * 0.3)), max(24, int((v1 - v0) * 0.3))
    crect = ((u0 + u1 - cw) // 2, (v0 + v1 - cd) // 2, (u0 + u1 + cw) // 2, (v0 + v1 + cd) // 2)
    crown = rng.random()
    if crown < 0.12 and min(u1 - u0, v1 - v0) >= 120:
        # helipad
        b.ring(rect, ytop, ytop + 4, 1, P["concrete_light_0"])
        cu, cv = (u0 + u1) // 2, (v0 + v1) // 2
        r = min(u1 - u0, v1 - v0) // 2 - 6
        b.cylinder(cu, cv, r, ytop, ytop + 2, P["concrete_dark_2"])
        b.box(cu - 6, ytop + 2, cv - 1, cu + 6, ytop + 3, cv + 1, P["marking_yellow"])
        b.box(cu - 6, ytop + 2, cv - 6, cu - 4, ytop + 3, cv + 6, P["marking_yellow"])
        b.box(cu + 4, ytop + 2, cv - 6, cu + 6, ytop + 3, cv + 6, P["marking_yellow"])
        for (a, c) in ((u0 + 1, v0 + 1), (u1 - 2, v0 + 1), (u0 + 1, v1 - 2), (u1 - 2, v1 - 2)):
            b.box(a, ytop + 4, c, a + 1, ytop + 5, c + 1, P["light_red_beacon"])
        b.top = ytop + 5
    elif crown < 0.40:
        # spire
        cu, cv = (u0 + u1) // 2, (v0 + v1) // 2
        b.ring(crect, ytop, ytop + 16, 1, mull)
        b.box(crect[0], ytop + 16, crect[1], crect[2], ytop + 17, crect[3], mull)
        hs = rng.randint(60, 140)
        b.box(cu - 1, ytop + 17, cv - 1, cu + 1, ytop + 17 + hs, cv + 1, P["steel_grey_2"])
        b.box(cu - 1, ytop + 17 + hs, cv - 1, cu + 1, ytop + 19 + hs, cv + 1, P["light_red_beacon"])
        roof_features(b, rect, ytop, "generic", rng, P["steel_dark_0"])
        b.top = ytop + 19 + hs
    elif crown < 0.68:
        # glass crown with steel frame
        inset = 4
        cr = (u0 + inset, v0 + inset, u1 - inset, v1 - inset)
        for k in range(4):
            r = (cr[0] + k * 3, cr[1] + k * 3, cr[2] - k * 3, cr[3] - k * 3)
            if r[2] - r[0] < 8 or r[3] - r[1] < 8:
                break
            b.ring(r, ytop + k * 6, ytop + k * 6 + 6, 1, glass)
            b.ring(r, ytop + k * 6 + 5, ytop + k * 6 + 6, 1, mull)
        roof_features(b, rect, ytop, "generic", rng, mull)
        b.top = ytop + 24
    else:
        roof_features(b, rect, ytop, "solar" if rng.random() < 0.3 else "generic", rng, span, core_rect=crect)
        b.top = ytop + 14
    b.floors = nfl


OFFICE_FACADE = ["concrete_light", "limestone", "concrete_mid", "stucco_ext_white", "granite_dark"]


def office(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    FH = 14
    nfl = b.spec.params.get("floors", 6)
    fac_fam = rng.choice(OFFICE_FACADE)
    fac = shade(fac_fam, rng)
    trim = shade(rng.choice(["concrete_dark", "granite_dark", "steel_dark"]), rng)
    glass = P[rng.choice(["glass_blue", "glass_dark", "glass_clear", "glass_teal"])]
    rebar = P["rebar_concrete_0"]
    rect = (0, 0, W, D)
    cols = column_grid(rect, 24, inset=1)
    foundation(b, rect, cols)
    cw, cd = max(14, W // 4), max(22, D // 3)
    crect = ((W - cw) // 2, (D - cd) // 2 + 2, (W + cw) // 2, (D + cd) // 2 + 2)
    if crect[3] > D - 2:
        crect = (crect[0], D - 2 - cd, crect[2], D - 2)
    icol = [c for c in cols if not (crect[0] - 3 <= c[0] <= crect[2] + 1 and crect[1] - 3 <= c[1] <= crect[3] + 1)]
    ytop = G + nfl * FH
    columns(b, icol, G, ytop, rebar)
    lit = P["glass_lit_cool"]
    for f in range(nfl):
        y = G + f * FH
        if f > 0:
            b.slab(rect, y, rebar)
        b.ring(rect, y, y + FH - 1, 1, fac)
        if f == 0:
            b.face_box("F", rect, 3, W - 3, y + 1, y + FH - 3, P["glass_clear"])
            b.face_box("F", rect, W // 2 - 3, W // 2 + 3, y, y + 10, 0)
            b.face_box("F", rect, W // 2 - 8, W // 2 + 8, y + 11, y + 12, trim, t=6, out=6)
        else:
            for face in "FBLR":
                a0, a1 = b.face_len(face, rect)
                b.face_box(face, rect, a0 + 2, a1 - 2, y + 4, y + 11, glass)
                a = a0 + 3
                while a < a1 - 6:
                    g = rng.randint(6, 16)
                    if rng.random() < 0.3:
                        b.face_box(face, rect, a, min(a1 - 2, a + g), y + 4, y + 11, lit)
                    a += g + rng.randint(2, 8)
        core(b, crect, y, FH, rebar, stair=True)
        if f > 0:
            partitions(b, rect, crect, y, FH, P["plaster_white_2"])
    # pilasters (continuous, protruding)
    for face in "FBLR":
        a0, a1 = b.face_len(face, rect)
        for a in list(range(a0, a1 - 1, 24)) + [a1 - 2]:
            b.face_box(face, rect, a, a + 2, G, ytop, trim, t=1, out=1)
    b.slab(rect, ytop, rebar)
    b.lodbox(0, G, 0, W, ytop, D, fac, 0.45)
    if rng.random() < 0.25 and W > 30:
        roof_garden(b, rect, ytop, rng)
        b.ring(rect, ytop, ytop + 4, 1, P["glass_clear"])
    else:
        roof_features(b, rect, ytop, "solar" if rng.random() < 0.25 else "generic", rng, trim, core_rect=crect)
    if rng.random() < 0.3:
        neon = P[rng.choice(["neon_cyan", "neon_pink", "neon_amber"])]
        b.face_box("F", rect, W // 4, W - W // 4, ytop + 5, ytop + 11, P["steel_dark_0"], t=1, out=0)
        b.face_box("F", rect, W // 4 + 2, W - W // 4 - 2, ytop + 7, ytop + 9, neon, t=1, out=1)
    b.top = ytop + 14
    b.floors = nfl


APT_FACADE = ["brick_red", "brick_brown", "brick_yellow", "plaster_cream", "plaster_peach", "stucco_ext_white",
              "stucco_ext_sand", "stucco_ext_coral", "stucco_ext_aqua", "plaster_pink", "plaster_mint", "plaster_sky"]


def apartment(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    FH = 12
    nfl = b.spec.params.get("floors", 6)
    coastal = b.spec.zone == 2
    fam = rng.choice(APT_FACADE[3:] if coastal else APT_FACADE)
    fac = shade(fam, rng)
    trim = shade(rng.choice(["concrete_light", "limestone", "plaster_white"]), rng)
    glass = P[rng.choice(["glass_dark", "glass_clear", "glass_blue"])]
    rebar = P["rebar_concrete_0"]
    rect = (0, 0, W, D)
    cols = column_grid(rect, 24, inset=1)
    foundation(b, rect, cols)
    ytop = G + nfl * FH
    corr = (2, D // 2 - 3, W - 2, D // 2 + 3)
    cu = W // 2
    crect = (cu - 7, D // 2 - 12, cu + 7, D // 2 + 12) if D >= 32 else (cu - 7, 2, cu + 7, D - 2)
    columns(b, [c for c in cols if c[0] in (1, W - 3) or c[1] in (1, D - 3)], G, ytop, rebar)
    retail = (not coastal and rng.random() < 0.5) or (coastal and rng.random() < 0.3)
    bay = rng.choice((16, 18, 20))
    lit = P["glass_lit_warm"]
    rail = P[rng.choice(["steel_dark_0", "steel_white", "steel_grey_1"])]
    glass_rail = coastal and rng.random() < 0.6
    bal_style = rng.random()
    for f in range(nfl):
        y = G + f * FH
        if f > 0:
            b.slab(rect, y, rebar)
        b.ring(rect, y, y + FH - 1, 1, fac)
        b.ring(rect, y + FH - 1, y + FH, 1, trim)
        if f == 0 and retail:
            b.face_box("F", rect, 2, W - 2, y + 1, y + FH - 3, P["glass_lit_shop"] if rng.random() < 0.5 else P["glass_clear"])
            col = P[rng.choice(["fabric_red", "fabric_green", "fabric_blue", "fabric_orange", "fabric_stripe_white"])]
            b.face_box("F", rect, 2, W - 2, y + FH - 3, y + FH - 2, col, t=5, out=5)
        elif f == 0:
            punched_windows(b, rect, "FBLR", y, bay, 6, 6, 4, glass, lit, 0.3, trim)
            b.face_box("F", rect, cu - 3, cu + 3, y, y + 10, P["glass_clear"])
        else:
            punched_windows(b, rect, "BLR", y, bay, 6, 7, 3, glass, lit, 0.35, trim)
            # front: balcony doors + balconies
            a0, a1 = 0, W
            n = max(1, (a1 - a0) // bay)
            bw = (a1 - a0) / n
            for i in range(n):
                s = int(a0 + i * bw + (bw - 6) / 2)
                if s < 3 or s + 6 > W - 3:
                    continue
                if bal_style < 0.7 and (i % 2 == f % 2 or bal_style < 0.35):
                    b.face_box("F", rect, s, s + 6, y, y + 9, lit if rng.random() < 0.3 else glass)
                    balcony(b, rect, "F", s - 3, s + 9, y, trim, rail, depth=6, glass_rail=glass_rail)
                else:
                    b.face_box("F", rect, s, s + 6, y + 3, y + 10, lit if rng.random() < 0.3 else glass)
        # interior: corridor walls with doors, unit partitions, stair core
        if D >= 20:
            b.box(2, y, corr[1], W - 2, y + FH - 1, corr[1] + 1, P["plaster_white_0"])
            b.box(2, y, corr[3] - 1, W - 2, y + FH - 1, corr[3], P["plaster_white_0"])
            for u in range(bay, W - 2, bay):
                b.box(u, y, 1, u + 1, y + FH - 1, corr[1], P["plaster_white_1"])
                b.box(u, y, corr[3], u + 1, y + FH - 1, D - 1, P["plaster_white_1"])
                b.box(u + 2, y, corr[1], u + 10, y + min(FH - 1, 16), corr[1] + 1, 0)
                b.box(u + 2, y, corr[3] - 1, u + 10, y + min(FH - 1, 16), corr[3], 0)
        core(b, crect, y, FH, rebar, door_face="F")
    b.slab(rect, ytop, rebar)
    b.lodbox(0, G, 0, W, ytop, D, fac, 0.3)
    r = rng.random()
    if nfl <= 5 and r < 0.35:
        gable_roof(b, rect, ytop, shade(rng.choice(["roof_terracotta", "roof_slate"]), rng), fac)
        b.top = ytop + min(W, D) // 4 + 2
    elif coastal and r < 0.5 and W > 30:
        b.ring(rect, ytop, ytop + 4, 1, P["glass_clear"])
        roof_pool(b, rect, ytop, rng)
        b.top = ytop + 6
    else:
        roof_features(b, rect, ytop, "generic", rng, trim, core_rect=crect)
        b.top = ytop + 14
    b.floors = nfl


def gable_roof(b, rect, y, tile, wall, hip=False, overhang=1, run=2):
    """Stepped pitched roof, 1 voxel up per `run` voxels in; ridge along the longer side."""
    u0, v0, u1, v1 = rect
    along_u = (u1 - u0) >= (v1 - v0)
    k = 0
    while True:
        d = run * k
        if along_u:
            va, vb = v0 - overhang + d, v1 + overhang - d
            ua, ub = (u0 - overhang + (d if hip else 0)), (u1 + overhang - (d if hip else 0))
            if vb - va < 2 or ub - ua < 2:
                break
            b.box(ua, y + k, va, ub, y + k + 1, min(vb, va + run), tile)
            b.box(ua, y + k, max(va, vb - run), ub, y + k + 1, vb, tile)
            if not hip:
                b.box(u0, y + k, va + run, u0 + 1, y + k + 1, vb - run, wall)
                b.box(u1 - 1, y + k, va + run, u1, y + k + 1, vb - run, wall)
            else:
                b.box(ua, y + k, va, min(ub, ua + run), y + k + 1, vb, tile)
                b.box(max(ua, ub - run), y + k, va, ub, y + k + 1, vb, tile)
        else:
            ua, ub = u0 - overhang + d, u1 + overhang - d
            va, vb = (v0 - overhang + (d if hip else 0)), (v1 + overhang - (d if hip else 0))
            if ub - ua < 2 or vb - va < 2:
                break
            b.box(ua, y + k, va, min(ub, ua + run), y + k + 1, vb, tile)
            b.box(max(ua, ub - run), y + k, va, ub, y + k + 1, vb, tile)
            if not hip:
                b.box(ua + run, y + k, v0, ub - run, y + k + 1, v0 + 1, wall)
                b.box(ua + run, y + k, v1 - 1, ub - run, y + k + 1, v1, wall)
            else:
                b.box(ua, y + k, va, ub, y + k + 1, min(vb, va + run), tile)
                b.box(ua, y + k, max(va, vb - run), ub, y + k + 1, vb, tile)
        k += 1
    return y + k


HOUSE_WALL = ["plaster_white", "plaster_cream", "plaster_peach", "plaster_pink", "plaster_mint", "plaster_sky",
              "plaster_yellow", "stucco_ext_white", "stucco_ext_terra", "brick_red", "brick_yellow",
              "wood_painted_white", "wood_painted_blue"]


def house(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    FH = 12
    nfl = b.spec.params.get("floors", 2)
    wall = shade(rng.choice(HOUSE_WALL), rng)
    trim = shade(rng.choice(["plaster_white", "wood_painted_white", "limestone"]), rng)
    glass = P["glass_dark"]
    lit = P["glass_lit_warm"]
    rect = (0, 0, W, D)
    cols = [(1, 1), (W - 3, 1), (1, D - 3), (W - 3, D - 3)]
    foundation(b, rect, cols)
    # upper floors can be slightly smaller
    rects = [rect]
    for f in range(1, nfl):
        if rng.random() < 0.3 and W > 28:
            r = rects[-1]
            rects.append((r[0], r[1], r[2] - rng.randint(4, 10), r[3]))
        else:
            rects.append(rects[-1])
    for f in range(nfl):
        y = G + f * FH
        r = rects[f]
        if f > 0:
            b.slab(rects[f - 1], y, P["concrete_mid_0"])
            if rects[f - 1] != r:   # terrace railing on the step
                rr = rects[f - 1]
                b.box(r[2], y, rr[1], rr[2], y + 4, rr[1] + 1, trim)
                b.box(r[2], y, rr[3] - 1, rr[2], y + 4, rr[3], trim)
                b.box(rr[2] - 1, y, rr[1], rr[2], y + 4, rr[3], trim)
        b.ring(r, y, y + FH - 1, 1, wall)
        columns(b, [(r[0] + 1, r[1] + 1), (r[2] - 3, r[1] + 1), (r[0] + 1, r[3] - 3), (r[2] - 3, r[3] - 3)],
                y, y + FH - 1, P["rebar_concrete_1"])
        punched_windows(b, r, "FBLR", y, rng.choice((12, 14, 16)), 6, 6, 4, glass, lit, 0.3, trim)
        if f == 0:
            mid = (r[0] + r[2]) // 2
            b.face_box("F", r, mid - 4, mid + 4, y, y + min(FH - 1, 16), 0)
            b.face_box("F", r, mid - 4, mid + 4, y + 9, y + 10, trim, t=4, out=4)
        # interior partitions
        if r[2] - r[0] > 16:
            pu = (r[0] + r[2]) // 2 + 3
            b.box(pu, y, r[1] + 1, pu + 1, y + FH - 1, r[3] - 1, P["plaster_white_0"])
            dv = rng.randint(r[1] + 3, max(r[1] + 3, r[3] - 7))
            b.box(pu, y, dv, pu + 1, y + min(FH - 1, 16), dv + 8, 0)
        if f < nfl - 1 and D >= 20:
            stairs(b, r[0] + 2, r[1] + 2, y, FH, P["wood_dark_0"], lane=3)
    rt = rects[-1]
    ytop = G + nfl * FH
    b.slab(rt, ytop, P["concrete_mid_0"])
    b.lodbox(0, G, 0, W, ytop, D, wall, 0.2)
    rs = rng.random()
    if rs < 0.6:
        tile = shade(rng.choice(["roof_terracotta", "roof_terracotta", "roof_slate"]), rng)
        top = gable_roof(b, rt, ytop, tile, wall, hip=rs < 0.25)
        b.lodbox(rt[0], ytop, rt[1], rt[2], top, rt[3], tile, 0.0)
        b.top = top
        cu = rt[0] + 3
        b.box(cu, G, rt[3] - 5, cu + 3, top + 2, rt[3] - 2, shade("brick_red", rng))
    else:
        b.ring(rt, ytop, ytop + 4, 1, trim)
        if rng.random() < 0.5:
            b.box(rt[0] + 2, ytop, rt[1] + 2, rt[2] - 2, ytop + 1, rt[3] - 2, P["wood_light_1"])
            b.box(rt[0] + 3, ytop + 1, rt[1] + 3, rt[0] + 11, ytop + 2, rt[1] + 7, P["fabric_stripe_white"])
        if rng.random() < 0.4:
            solar_row(b, rt[0] + 3, rt[2] - 3, rt[3] - 9, ytop)
        b.top = ytop + 4
    # front terrace in the setback
    if rng.random() < 0.6:
        b.face_box("F", rect, 2, W - 2, G - 1, G, P["wood_light_0"], t=8, out=8)
        b.face_box("F", rect, 2, W - 2, G, G + 3, trim, t=1, out=8)
        b.face_box("F", rect, W // 2 - 3, W // 2 + 3, G, G + 3, 0, t=1, out=8)
    b.floors = nfl


SHOP_FACADE = ["plaster_white", "plaster_cream", "brick_red", "stucco_ext_white", "stucco_ext_sand", "plaster_yellow",
               "plaster_mint", "concrete_light", "stucco_ext_coral"]


def shop(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    nfl = b.spec.params.get("floors", 2)
    fac = shade(rng.choice(SHOP_FACADE), rng)
    trim = shade(rng.choice(["concrete_dark", "plaster_white", "limestone", "wood_dark"]), rng)
    rebar = P["rebar_concrete_0"]
    rect = (0, 0, W, D)
    cols = column_grid(rect, 20, inset=1)
    foundation(b, rect, cols)
    FH0, FH = 18, 12
    ytop = G + FH0 + (nfl - 1) * FH
    columns(b, cols, G, ytop, rebar)
    # ground floor storefront
    y = G
    b.ring(rect, y, y + FH0 - 1, 1, fac)
    b.face_box("F", rect, 2, W - 2, y + 1, y + FH0 - 5, P["glass_lit_shop"] if rng.random() < 0.6 else P["glass_clear"])
    for a in range(2, W - 2, 8):
        b.face_box("F", rect, a, a + 1, y + 1, y + FH0 - 5, P["steel_dark_0"])
    mid = W // 2
    b.face_box("F", rect, mid - 3, mid + 3, y, y + 10, 0)
    aw = P[rng.choice(["fabric_red", "fabric_green", "fabric_blue", "fabric_orange", "fabric_stripe_white"])]
    b.face_box("F", rect, 1, W - 1, y + FH0 - 5, y + FH0 - 4, aw, t=6, out=6)
    b.face_box("F", rect, 1, W - 1, y + FH0 - 4, y + FH0 - 3, aw, t=3, out=3)
    b.face_box("F", rect, 2, W - 2, y + FH0 - 3, y + FH0 - 1, trim, t=1, out=1)
    neon = P[rng.choice(["neon_cyan", "neon_pink", "neon_amber", "light_warm"])]
    b.face_box("F", rect, W // 4, W - W // 4, y + FH0 - 3, y + FH0 - 2, neon, t=1, out=2)
    b.box(2, y, D - 8, W - 2, y + FH0 - 1, D - 7, P["plaster_white_0"])     # stock room wall
    b.box(W // 2 - 2, y, D - 8, W // 2 + 6, y + 16, D - 7, 0)
    for f in range(1, nfl):
        y = G + FH0 + (f - 1) * FH
        b.slab(rect, y, rebar)
        b.ring(rect, y, y + FH - 1, 1, fac)
        punched_windows(b, rect, "FBLR", y, 14, 6, 6, 4, P["glass_dark"], P["glass_lit_warm"], 0.35, trim)
        if f == 1 and W >= 16 and D >= 16:
            b.box(W // 2, y, 1, W // 2 + 1, y + FH - 1, D - 1, P["plaster_white_1"])
            b.box(W // 2, y, D // 2 - 2, W // 2 + 1, y + 16, D // 2 + 6, 0)
    # interior stair at the back
    for f in range(nfl - 1):
        y = G + (FH0 + (f - 1) * FH if f > 0 else 0)
        fh = FH0 if f == 0 else FH
        if D >= fh + 10 and W >= 10:
            stairs(b, W - 10, D - fh - 6 if D - fh - 6 > 2 else 2, y, fh, P["concrete_mid_1"], lane=4)
    b.slab(rect, ytop, rebar)
    b.lodbox(0, G, 0, W, ytop, D, fac, 0.3)
    roof_features(b, rect, ytop, "generic", rng, trim)
    if rng.random() < 0.25 and W >= 24:
        # rooftop billboard
        bu = W // 2 - 10
        for p in (bu + 2, bu + 17):
            b.box(p, ytop, D // 2, p + 1, ytop + 12, D // 2 + 1, P["steel_grey_1"])
        b.box(bu, ytop + 12, D // 2, bu + 20, ytop + 22, D // 2 + 1, P[rng.choice(["fabric_red", "fabric_blue", "plastic_white"])])
        b.box(bu, ytop + 22, D // 2 - 1, bu + 20, ytop + 23, D // 2, P["light_warm"])
    b.top = ytop + 24
    b.floors = nfl


def warehouse(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    H = rng.randint(40, 60)
    sheet = shade(rng.choice(["sheet_grey", "sheet_blue", "sheet_green", "sheet_white"]), rng)
    door_col = shade(rng.choice(["sheet_white", "sheet_grey"]), rng)
    steel = P[rng.choice(["steel_dark_1", "steel_grey_0", "steel_yellow"])]
    rect = (0, 0, W, D)
    cols = column_grid(rect, 24, inset=1)
    foundation(b, rect, cols)
    ytop = G + H
    b.ring(rect, G, G + 6, 1, P["concrete_mid_1"])            # plinth
    b.ring(rect, G + 6, ytop, 1, sheet)
    perim = [c for c in cols if c[0] in (1, W - 3) or c[1] in (1, D - 3)]
    inner = [c for c in cols if c not in perim and (c[0] // 24) % 2 == 0]
    columns(b, perim + inner, G, ytop, steel)
    # ribbon skylight windows near the eave
    for face in "LR":
        a0, a1 = b.face_len(face, rect)
        b.face_box(face, rect, a0 + 4, a1 - 4, ytop - 8, ytop - 4, P["glass_clear"])
    # trusses
    for u in range(4, W - 2, 24):
        b.box(u, ytop - 2, 1, u + 1, ytop, D - 1, steel)
        b.line((u, ytop - 2, 1), (u, ytop - 6, D // 2), steel)
        b.line((u, ytop - 6, D // 2), (u, ytop - 2, D - 2), steel)
    # roof
    if rng.random() < 0.5 and W >= 48:
        tooth = 32
        for u in range(0, W, tooth):
            ue = min(W, u + tooth)
            n = ue - u
            for k in range(min(n, 24)):
                hh = int(k * 12 / 24)
                b.box(u + k, ytop + hh, 0, u + k + 1, ytop + hh + 1, D, sheet)
            b.box(min(W - 1, u + 23), ytop, 0, min(W, u + 24), ytop + 12, D, P["glass_clear"])
        b.lodbox(0, G, 0, W, ytop + 12, D, sheet, 0.1)
        b.top = ytop + 13
    else:
        top = gable_roof(b, rect, ytop, sheet, sheet, overhang=1, run=6)
        b.lodbox(0, G, 0, W, top, D, sheet, 0.1)
        b.top = top
        for v in range(8, D - 8, 16):
            b.box(W // 4, top - 1, v, 3 * W // 4, top, v + 4, P["glass_clear"])
    # loading doors + dock
    nd = max(1, (W - 16) // 28)
    for i in range(nd):
        a = 8 + i * 28
        if a + 20 > W - 4:
            break
        if rng.random() < 0.25:
            b.face_box("F", rect, a, a + 20, G, G + 22, 0)
        else:
            b.face_box("F", rect, a, a + 20, G + 6, G + 22, door_col)
            b.face_box("F", rect, a, a + 20, G, G + 6, P["concrete_mid_1"])
        for r in range(a, a + 20, 4):
            b.face_box("F", rect, r, r + 1, G + 6, G + 22, P["steel_dark_0"], t=1, out=1)
    b.face_box("F", rect, 4, W - 4, G - 1, G + 5, P["concrete_mid_2"], t=10, out=10)
    b.face_box("F", rect, 4, W - 4, G + 5, G + 6, P["steel_yellow"], t=1, out=10)
    # office corner, two storeys
    ou1, ov1 = min(W - 2, 32), min(D - 2, 24)
    orect = (1, 1, ou1, ov1)
    for f in range(2):
        y = G + f * 12
        if f > 0:
            b.slab(orect, y, P["concrete_mid_0"])
        b.box(ou1 - 1, y, 1, ou1, y + 11, ov1, P["plaster_white_1"])
        b.box(1, y, ov1 - 1, ou1, y + 11, ov1, P["plaster_white_1"])
        b.box(ou1 - 1, y, ov1 // 2 - 2, ou1, y + 16, ov1 // 2 + 6, 0)
        b.face_box("L", rect, 4, ov1 - 4, y + 4, y + 9, P["glass_clear"])
    b.slab(orect, G + 24, P["concrete_mid_0"])
    if ov1 > 20:
        stairs(b, ou1 - 9, 3, G, 12, P["concrete_mid_1"], lane=4)
    b.floors = 1


# --------------------------------------------------------------- airbase ----
def hangar(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G     # canonical: front faces the runway; W = door span
    rect = (0, 0, W, D)
    cols = column_grid(rect, 24, inset=1)
    foundation(b, rect, cols)
    Hw = m(12.0)
    Hp = m(22.0)
    sheet = P["sheet_grey_1"]
    steel = P["steel_dark_1"]
    R = W / 2.0
    prev_h = None
    for u in range(W):
        x = (u + 0.5 - R) / R
        h = G + Hw + int((Hp - Hw) * math.sqrt(max(0.0, 1.0 - x * x)))
        lo = h if prev_h is None else min(h, prev_h)
        b.box(u, lo, 0, u + 1, h + 1, D, sheet)
        b.box(u, G, D - 1, u + 1, h, D, sheet)               # back wall follows the arch
        prev_h = h
    for v in range(2, D, 24):                               # arched ribs
        prev = None
        for u in range(W):
            x = (u + 0.5 - R) / R
            h = G + Hw + int((Hp - Hw) * math.sqrt(max(0.0, 1.0 - x * x)))
            lo = h if prev is None else min(h, prev)
            b.box(u, lo - 1, v, u + 1, h, v + 2, steel)
            prev = h
    b.box(0, G, 0, 2, G + Hw + 2, D, steel)
    b.box(W - 2, G, 0, W, G + Hw + 2, D, steel)
    # front: open door span with two partly opened sliding door panels
    pw = W // 5
    b.box(2, G, 0, 2 + pw, G + Hw + 6, 2, P["sheet_green_1"])
    b.box(W - 2 - pw, G, 0, W - 2, G + Hw + 6, 2, P["sheet_green_1"])
    b.box(0, G + Hw + 6, 0, W, G + Hw + 8, 2, steel)
    b.box(W // 2 - 6, G + Hw + 4, 0, W // 2 + 6, G + Hw + 6, 1, P["light_warm"])
    # small workshop office inside the back
    orect = (4, D - 24, 28, D - 2)
    b.ring(orect, G, G + 12, 1, P["plaster_white_1"])
    b.slab(orect, G + 12, P["concrete_mid_0"])
    b.face_box("F", orect, 8, 18, G + 4, G + 9, P["glass_lit_cool"])
    b.face_box("F", orect, 20, 24, G, G + 9, 0)
    b.lodbox(0, G, 0, W, G + Hp, D, sheet, 0.0)
    b.top = G + Hp + 2


def atc_tower(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    rect = (0, 0, W, D)
    foundation(b, rect, [(2, 2), (W - 4, 2), (2, D - 4), (W - 4, D - 4)])
    FH = 16
    H = m(32.0)
    conc = P["concrete_light_1"]
    for f in range(H // FH):
        y = G + f * FH
        if f > 0:
            b.slab(rect, y, P["rebar_concrete_0"])
        b.ring(rect, y, y + FH, 2, conc)
        b.face_box("F", rect, W // 2 - 2, W // 2 + 2, y + 4, y + 12, P["glass_dark"])
        stairs(b, 3, 3, y, FH, P["rebar_concrete_1"], lane=4)
    b.face_box("F", rect, W // 2 - 3, W // 2 + 3, G, G + 10, 0)
    y = G + H
    cab = (-13, -13, W + 13, D + 13)
    b.slab(cab, y, P["rebar_concrete_0"])
    b.ring(cab, y, y + 3, 1, P["concrete_dark_1"])
    b.ring(cab, y + 3, y + 19, 1, P["glass_teal"])
    for (a, c) in ((cab[0], cab[1]), (cab[2] - 1, cab[1]), (cab[0], cab[3] - 1), (cab[2] - 1, cab[3] - 1)):
        b.box(a, y + 3, c, a + 1, y + 19, c + 1, P["steel_dark_0"])
    b.box(cab[0] + 4, y, cab[1] + 4, cab[0] + 10, y + 4, cab[1] + 8, P["screen_green"])
    b.slab((cab[0] - 2, cab[1] - 2, cab[2] + 2, cab[3] + 2), y + 20, P["concrete_dark_1"])
    cu, cv = W // 2, D // 2
    b.cylinder(cu, cv, 9.5, y + 20, y + 36, P["concrete_light_0"])
    b.box(cu - 16, y + 37, cv - 2, cu + 17, y + 41, cv + 3, P["steel_grey_2"])
    b.box(cu, y + 36, cv, cu + 1, y + 37, cv + 1, P["steel_grey_2"])
    b.box(cu, y + 41, cv, cu + 1, y + 46, cv + 1, P["light_red_beacon"])
    b.lodbox(0, G, 0, W, G + H, D, conc, 0.1)
    b.lodbox(cab[0], y, cab[1], cab[2], y + 20, cab[3], P["glass_teal"], 0.9)
    b.top = y + 46


def hq(b):
    rng = b.rng
    W, D, G = b.W, b.D, b.G
    rect = (0, 0, W, D)
    cols = column_grid(rect, 24, inset=1)
    foundation(b, rect, cols)
    FH = 16
    wall = P["concrete_dark_1"]
    for f in range(2):
        y = G + f * FH
        if f > 0:
            b.slab(rect, y, P["rebar_concrete_0"])
        b.ring(rect, y, y + FH - 1, 1, wall)
        columns(b, cols, y, y + FH - 1, P["rebar_concrete_0"])
        punched_windows(b, rect, "BLR", y, 12, 6, 6, 5, P["glass_teal"], P["glass_lit_cool"], 0.6)
        b.face_box("F", rect, 4, W - 4, y + 3, y + 12, P["glass_teal"])
        b.box(W // 2, y, 1, W // 2 + 1, y + FH - 1, D - 1, P["plaster_white_1"])
        b.box(W // 2, y, D // 2 - 2, W // 2 + 1, y + 16, D // 2 + 6, 0)
    b.face_box("F", rect, W // 2 - 4, W // 2 + 4, G, G + 11, 0)
    b.face_box("F", rect, 2, W - 2, G + 13, G + 15, P["steel_dark_0"], t=22, out=22)  # entrance canopy
    for a in (4, W - 6):
        b.face_box("F", rect, a, a + 2, G, G + 13, P["steel_dark_0"], t=2, out=21)
    stairs(b, W - 13, 2, G, FH, P["rebar_concrete_1"], lane=5)
    ytop = G + 2 * FH
    b.slab(rect, ytop, P["rebar_concrete_0"])
    roof_features(b, rect, ytop, "generic", rng, wall)
    antenna(b, 3, 3, ytop, 48)
    # operations terminal (the HQ computer) on the apron in front of the entrance
    tu = W // 2
    b.face_box("F", rect, tu - 6, tu + 6, G, G + 4, P["steel_dark_1"], t=6, out=12)
    b.face_box("F", rect, tu - 5, tu + 5, G + 4, G + 9, P["screen_green"], t=1, out=8)
    b.lodbox(0, G, 0, W, ytop, D, wall, 0.4)
    b.top = ytop + 50


def fuel_tank(b):
    W, D, G = b.W, b.D, b.G
    rect = (0, 0, W, D)
    foundation(b, rect, [])
    r = m(b.spec.params.get("radius", 7.5))
    cu, cv = W // 2, D // 2
    H = m(11.0)
    b.cylinder(cu, cv, r + 1, G - 1, G, P["concrete_mid_1"])
    b.cylinder(cu, cv, r, G, G + H, P["steel_white"], hollow=True, t=1)
    b.cylinder(cu, cv, r, G + H, G + H + 1, P["steel_white"])
    b.cylinder(cu, cv, r * 0.6, G + H + 1, G + H + 2, P["steel_grey_1"])
    b.box(cu - r - 1, G, cv, cu - r, G + H + 2, cv + 1, P["steel_yellow"])
    for k in range(0, H, 3):
        b.box(cu - r - 2, G + k, cv - 1, cu - r - 1, G + k + 1, cv + 2, P["steel_yellow"])
    b.box(cu - r, G + H // 2, cv - r, cu + r, G + H // 2 + 2, cv - r + 1, P["marking_yellow"])
    b.lodbox(cu - r, G, cv - r, cu + r, G + H + 1, cv + r, P["steel_white"], 0.0)
    b.top = G + H + 2


def icbm_pad(b):
    """Concrete launch deck with flame trench, steel launch ring, service gantry, cryo tanks."""
    W, D, G = b.W, b.D, b.G
    rect = (0, 0, W, D)
    foundation(b, rect, column_grid(rect, 24, inset=1))
    cu, cv = W // 2, D // 2
    deck = m(2.4)
    conc = P["concrete_mid_1"]
    b.box(0, G, 0, W, G + deck, D, conc)
    b.box(cu - 8, G, 0, cu + 8, G + deck, D, 0)                         # flame trench
    b.box(cu - 8, G - 1, 0, cu + 8, G, D, P["concrete_dark_2"])
    b.box(cu - 6, G, cv - 6, cu + 6, G + 4, cv + 6, P["steel_dark_1"])  # deflector wedge
    b.cylinder(cu, cv, 7.0, G + deck - 2, G + deck, P["steel_dark_0"], hollow=True, t=2)
    b.box(cu - 9, G + deck - 2, cv - 2, cu + 9, G + deck, cv + 2, P["steel_dark_0"])
    for side in (-1, 1):
        b.box(cu + side * 63 - 3, G + deck, 4, cu + side * 63 + 2, G + deck + m(5.2), D - 4, P["concrete_dark_1"])
    # gantry tower (truss) beside the ring
    gu, gv, gw = cu + 18, cv - 5, 10
    top = G + deck + m(24.0)
    for (a, c) in ((gu, gv), (gu + gw, gv), (gu, gv + gw), (gu + gw, gv + gw)):
        b.box(a, G + deck, c, a + 1, top, c + 1, P["steel_red"])
    for y in range(G + deck + 6, top, 12):
        b.ring((gu, gv, gu + gw + 1, gv + gw + 1), y, y + 1, 1, P["steel_red"])
        b.line((gu, y, gv), (gu + gw, y + 11, gv), P["steel_red"])
        b.line((gu, y, gv + gw), (gu + gw, y + 11, gv + gw), P["steel_red"])
        b.box(gu + 1, y, gv + 1, gu + gw, y + 1, gv + gw, P["steel_grey_0"])
    b.box(gu - 14, top - 4, cv - 1, gu + 1, top - 2, cv + 3, P["steel_yellow"])  # umbilical arm
    b.box(gu + gw // 2, top, gv + gw // 2, gu + gw // 2 + 1, top + 24, gv + gw // 2 + 1, P["steel_grey_2"])
    b.box(gu + gw // 2, top + 24, gv + gw // 2, gu + gw // 2 + 1, top + 25, gv + gw // 2 + 1, P["light_red_beacon"])
    for tv in (8, D - 18):
        b.cylinder(12, tv + 5, 9.0, G + deck, G + deck + m(5.5), P["steel_white"], hollow=True)
        b.cylinder(12, tv + 5, 9.0, G + deck + m(5.5), G + deck + m(5.5) + 1, P["steel_white"])
    b.lodbox(0, G, 0, W, G + deck, D, conc, 0.0)
    b.lodbox(gu, G + deck, gv, gu + gw, top, gv + gw, P["steel_red"], 0.0)
    b.top = top + 25


def pier(b):
    """Wooden marina pier on concrete pilings. Canonical v runs out to sea."""
    W, D, G = b.W, b.D, b.G
    deck = P["wood_light_1"]
    for v in range(0, D, 16):
        for u in (1, W - 3):
            b.box(u, 0, v, u + 2, G - 1, v + 2, P["concrete_mid_1"])
            b.box(u, 0, v, u + 2, 2, v + 2, P["foundation_0"])
    b.box(0, G - 2, 0, W, G - 1, D, P["wood_dark_1"])
    for v in range(0, D, 2):
        b.box(0, G - 1, v, W, G, v + 1, deck)
        b.box(0, G - 1, v + 1, W, G, v + 2, P["wood_light_2"])
    for v in range(8, D, 24):
        for u in (0, W - 1):
            b.box(u, G, v, u + 1, G + 2, v + 1, P["steel_dark_0"])     # bollards
    for v in range(12, D, 48):
        b.box(W // 2, G, v, W // 2 + 1, G + 20, v + 1, P["steel_dark_0"])
        b.box(W // 2 - 1, G + 20, v - 1, W // 2 + 2, G + 21, v + 2, P["light_warm"])
    b.lodbox(0, G - 2, 0, W, G, D, deck, 0.0)
    b.top = G + 21


def bridge(b):
    """Concrete road bridge: piers to the river bed, girders, deck, sidewalks, railings,
    and (for the coastal highway) two cable-stayed pylons. Built in world-local axes."""
    sp = b.spec
    p = sp.params
    axis = p["axis"]
    deck_pts = p["deck"]
    w = m(p["width"])
    s = m(p["sidewalk"])
    Wx, Dz, G = b.Wx, b.Dz, b.G
    # Work in a frame where 'a' runs along the bridge and 'c' across it, then map to x/z.
    L = Wx if axis == "x" else Dz
    C = Dz if axis == "x" else Wx
    deck_a = [((q[0] if axis == "x" else q[2]) - (sp.x0 if axis == "x" else sp.z0)) / V for q in deck_pts]
    deck_v = [m(q[1] - sp.found_y) for q in deck_pts]

    def yd_at(a):
        """Deck top (voxels) at position a along the bridge: step-wise from the deck samples."""
        if a <= deck_a[0]:
            return deck_v[0]
        for k in range(len(deck_a) - 1):
            if a < (deck_a[k] + deck_a[k + 1]) * 0.5:
                return deck_v[k]
        return deck_v[-1]

    yd = max(deck_v)
    ops = []

    def put(a0, y0, c0, a1, y1, c1, val):
        if axis == "x":
            b.ops.append((a0, y0, c0, a1, y1, c1, val)) if a1 > a0 and y1 > y0 and c1 > c0 else None
        else:
            b.ops.append((c0, y0, a0, c1, y1, a1, val)) if a1 > a0 and y1 > y0 and c1 > c0 else None

    from terrain import height as th
    base_a = sp.x0 if axis == "x" else sp.z0
    other = (sp.z0 + sp.z1) / 2 if axis == "x" else (sp.x0 + sp.x1) / 2
    # piers every ~24 m, down into the bed
    for a in range(16, L - 8, 96):
        am = base_a + (a + 4) * V
        ground = float(th(am, other) if axis == "x" else th(other, am))
        g = max(0, m(ground - sp.found_y) - 6)
        yp = yd_at(a + 4)
        for c in (C // 2 - w // 2 + 4, C // 2 + w // 2 - 12):
            put(a, g, c, a + 8, yp - 6, c + 8, P["rebar_concrete_0"])
            put(a, g, c, a + 8, g + 2, c + 8, P["foundation_0"])
        put(a - 2, yp - 8, 2, a + 10, yp - 6, C - 2, P["rebar_concrete_1"])     # pier cap
    # girders, deck, sidewalks, railings and lamps, segment by segment so the deck follows the profile
    seg = 16
    for a0 in range(0, L, seg):
        a1 = min(L, a0 + seg)
        y = yd_at(a0 + seg // 2)
        for c in range(4, C - 4, 16):
            put(a0, y - 6, c, a1, y - 2, c + 3, P["rebar_concrete_1"])
        put(a0, y - 2, 0, a1, y - 1, C, P["rebar_concrete_0"])
        put(a0, y - 1, s, a1, y, C - s, P["asphalt"])
        put(a0, y - 1, 0, a1, y + 1, s, P["concrete_light_2"])
        put(a0, y - 1, C - s, a1, y + 1, C, P["concrete_light_2"])
        for a in range(a0, a1, 8):
            put(a, y - 1, C // 2 - 1, a + 4, y, C // 2 + 1, P["asphalt_marking_yellow"])
            put(a, y + 1, 0, a + 1, y + 4, 1, P["steel_grey_1"])
            put(a, y + 1, C - 1, a + 1, y + 4, C, P["steel_grey_1"])
        put(a0, y + 4, 0, a1, y + 5, 1, P["steel_grey_1"])
        put(a0, y + 4, C - 1, a1, y + 5, C, P["steel_grey_1"])
    for a in range(20, L - 20, 120):                           # deck lamps
        y = yd_at(a)
        put(a, y + 1, 1, a + 1, y + 36, 2, P["steel_dark_0"])
        put(a, y + 36, 1, a + 1, y + 37, 5, P["light_warm"])
    if p.get("towers") and L > 300:
        for a in (L // 4, 3 * L // 4):
            yd = yd_at(a)
            hgt = yd + m(62.0)
            for c in (2, C - 8):
                put(a, max(0, yd - 40), c, a + 6, hgt, c + 6, P["concrete_light_1"])
            put(a, hgt - 12, 2, a + 6, hgt - 6, C - 2, P["concrete_light_1"])
            put(a, yd + 40, 2, a + 6, yd + 44, C - 2, P["concrete_light_1"])
            put(a + 2, hgt, C // 2 - 1, a + 4, hgt + 4, C // 2 + 1, P["light_red_beacon"])
            for c in (5, C - 5):
                for k in range(1, 7):
                    da = k * 28
                    for sgn in (-1, 1):
                        ea = a + 3 + sgn * da
                        if 0 <= ea < L:
                            p0 = (a + 3, hgt - 14 - k * 4, c)
                            p1 = (ea, yd + 1, c)
                            if axis == "x":
                                b.line(p0, p1, P["steel_white"])
                            else:
                                b.line((p0[2], p0[1], p0[0]), (p1[2], p1[1], p1[0]), P["steel_white"])
    # bridge is generated in world-local axes, so it must not be rotated
    b.front = "-z"
    if axis == "x":
        b.lodbox(0, yd - 6, 0, L, yd + 1, C, P["concrete_light_1"], 0.0)
    else:
        b.lodbox(0, yd - 6, 0, C, yd + 1, L, P["concrete_light_1"], 0.0)
    b.top = yd + 5


ARCHETYPES = {
    "tower": tower, "office": office, "apartment": apartment, "house": house, "shop": shop,
    "warehouse": warehouse, "hangar": hangar, "atc_tower": atc_tower, "hq": hq,
    "fuel_tank": fuel_tank, "icbm_pad": icbm_pad, "pier": pier, "bridge": bridge,
}
KIND_CODE = {k: i for i, k in enumerate(ARCHETYPES)}


def build(spec):
    """Return (ops int32[N,7] in building-local voxel coords, lod boxes, floors, top_y_vox)."""
    b = Builder(spec)
    if spec.kind == "bridge":
        b.W, b.D = b.Wx, b.Dz
    ARCHETYPES[spec.kind](b)
    ops, lod = b.finish()
    return ops, lod, b.floors, b.top * SUB_SCALE
