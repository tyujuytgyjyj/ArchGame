"""Standalone room-rectangle detection for furnishing (numpy only, no dependency on the rest of the pack).

The city generator does not store rooms: a floor is just slabs, 1-voxel walls and 4x9-voxel door openings.
This helper recovers furnishable rectangles from a boolean solid grid of ONE building:

    solid  : bool array [y, v, u] in WORLD voxels (25 cm), building-local, True = any solid voxel
    floors = detect_floors(solid)                    -> list of floor_y (first air layer above each slab)
    rooms  = detect_rooms(solid, floor_y, clear)     -> list[Room] (rectangles in world voxels)
    classify_rooms(kind, rooms, floor_index, rng)    -> fills room.kind

Method: walkable cells = floor slab below and `clear` layers of air above; erode by 2 cells so 1 m door gaps
close; label the cores; grow the labels back inside the walkable area; take maximal inscribed rectangles of
each region (several for L-shaped regions); find door openings along each rectangle border.
"""
from dataclasses import dataclass, field

import numpy as np

CELL_M = 0.25


@dataclass
class Room:
    u0: int
    v0: int
    u1: int
    v1: int
    floor_y: int
    clear: int
    doors: list = field(default_factory=list)   # dicts: side 'W'|'E'|'N'|'S', a0, a1 (span in world voxels along the side)
    kind: str = ""
    corridor: bool = False

    @property
    def w(self):
        return self.u1 - self.u0

    @property
    def d(self):
        return self.v1 - self.v0

    @property
    def area_m2(self):
        return self.w * self.d * CELL_M * CELL_M

    def keepouts(self, depth=4):
        """Rectangles (u0, v0, u1, v1) in world voxels that must stay free in front of each door."""
        out = []
        for dr in self.doors:
            a0, a1, s = dr["a0"], dr["a1"], dr["side"]
            if s == "W":
                out.append((self.u0, a0, self.u0 + depth, a1))
            elif s == "E":
                out.append((self.u1 - depth, a0, self.u1, a1))
            elif s == "N":
                out.append((a0, self.v0, a1, self.v0 + depth))
            else:
                out.append((a0, self.v1 - depth, a1, self.v1))
        return out


def detect_floors(solid, solid_frac=0.55, air_frac=0.45):
    sy, sv, su = solid.shape
    ys, vs, us = np.nonzero(solid)
    if len(ys) == 0:
        return []
    v0, v1, u0, u1 = vs.min(), vs.max() + 1, us.min(), us.max() + 1
    box = solid[:, v0:v1, u0:u1]
    frac = box.reshape(sy, -1).mean(axis=1)
    floors = []
    for y in range(sy - 2):
        if frac[y] >= solid_frac and frac[y + 1] < air_frac and (not floors or y - floors[-1] > 4):
            floors.append(y + 1)
    return floors


def _erode(m, r):
    out = m.copy()
    sv, su = m.shape
    for _ in range(r):
        p = np.pad(out, 1, constant_values=False)
        out = p[1:-1, 1:-1] & p[:-2, 1:-1] & p[2:, 1:-1] & p[1:-1, :-2] & p[1:-1, 2:]
        # diagonal neighbours too: box erosion
        out &= p[:-2, :-2] & p[:-2, 2:] & p[2:, :-2] & p[2:, 2:]
    return out


def _label(m):
    lab = np.zeros(m.shape, dtype=np.int32)
    n = 0
    sv, su = m.shape
    for v, u in zip(*np.nonzero(m)):
        if lab[v, u]:
            continue
        n += 1
        st = [(v, u)]
        lab[v, u] = n
        while st:
            cv, cu = st.pop()
            for dv, du in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                nv, nu = cv + dv, cu + du
                if 0 <= nv < sv and 0 <= nu < su and m[nv, nu] and not lab[nv, nu]:
                    lab[nv, nu] = n
                    st.append((nv, nu))
    return lab, n


def _grow(lab, walk, steps):
    lab = lab.copy()
    for _ in range(steps):
        p = np.pad(lab, 1)
        cand = np.zeros_like(lab)
        for sl in (p[:-2, 1:-1], p[2:, 1:-1], p[1:-1, :-2], p[1:-1, 2:]):
            cand = np.where((cand == 0) & (sl > 0), sl, cand)
        lab = np.where((lab == 0) & walk & (cand > 0), cand, lab)
    return lab


def _max_rect(mask):
    """Largest all-True axis-aligned rectangle: returns (v0, u0, v1, u1) or None (histogram method)."""
    sv, su = mask.shape
    h = np.zeros(su, dtype=np.int32)
    best, bestr = 0, None
    for v in range(sv):
        h = np.where(mask[v], h + 1, 0)
        st = []
        for u in range(su + 1):
            cur = h[u] if u < su else 0
            start = u
            while st and st[-1][1] >= cur:
                s, hh = st.pop()
                area = hh * (u - s)
                if area > best:
                    best, bestr = area, (v - hh + 1, s, v + 1, u)
                start = s
            st.append((start, cur))
    return bestr


def _doors_of(room, walk):
    sv, su = walk.shape
    doors = []

    def spans(cells):
        out, run = [], []
        for a, ok in cells:
            if ok:
                run.append(a)
            elif run:
                out.append((run[0], run[-1] + 1)); run = []
        if run:
            out.append((run[0], run[-1] + 1))
        return out

    sides = {
        "W": [(v, room.u0 - 1 >= 0 and walk[v, room.u0 - 1]) for v in range(room.v0, room.v1)],
        "E": [(v, room.u1 < su and walk[v, room.u1]) for v in range(room.v0, room.v1)],
        "N": [(u, room.v0 - 1 >= 0 and walk[room.v0 - 1, u]) for u in range(room.u0, room.u1)],
        "S": [(u, room.v1 < sv and walk[room.v1, u]) for u in range(room.u0, room.u1)],
    }
    for side, cells in sides.items():
        for a0, a1 in spans(cells):
            if 2 <= a1 - a0 <= 8:                      # door-sized gaps only; wider = open plan
                doors.append(dict(side=side, a0=int(a0), a1=int(a1)))
    return doors


def detect_rooms(solid, floor_y, clear=9, erode=2, min_cells=24, min_dim=3):
    sy, sv, su = solid.shape
    top = min(sy, floor_y + clear)
    walk = solid[floor_y - 1] & ~solid[floor_y:top].any(axis=0)
    core = _erode(walk, erode)
    lab, n = _label(core)
    lab = _grow(lab, walk, erode + 1)
    rooms = []
    for r in range(1, n + 1):
        mask = lab == r
        total = int(mask.sum())
        first = None
        for _ in range(4):
            rect = _max_rect(mask)
            if rect is None:
                break
            v0, u0, v1, u1 = (int(x) for x in rect)
            area = (v1 - v0) * (u1 - u0)
            if area < min_cells or min(v1 - v0, u1 - u0) < min_dim:
                break
            if first is not None and area < max(min_cells, 0.35 * first):
                break
            first = first or area
            room = Room(u0, v0, u1, v1, floor_y, clear)
            room.corridor = min(room.w, room.d) * CELL_M <= 1.6
            rooms.append(room)
            mask[v0:v1, u0:u1] = False
    for room in rooms:
        room.doors = _doors_of(room, walk)
    return rooms


def classify_rooms(kind, rooms, floor_index, rng):
    """Assign Room.kind from building type, size ranking and floor. Heuristic, documented in the README."""
    live = [r for r in rooms if not r.corridor]
    for r in rooms:
        if r.corridor:
            r.kind = "corridor"
    live.sort(key=lambda r: -r.area_m2)
    if not live:
        return rooms
    if kind in ("apartment", "house"):
        # the generator only makes a few big zones per unit (no bathrooms/bedrooms as such): cycle a plausible mix
        big = [r for r in live if r.area_m2 >= 7.5]
        small = [r for r in live if r.area_m2 < 7.5]
        cyc = ["living_room", "bedroom", "kitchen", "bedroom", "bedroom", "living_room", "kitchen"]
        for i, r in enumerate(big):
            r.kind = cyc[i % len(cyc)]
        for i, r in enumerate(small):
            r.kind = "bathroom" if i % 2 == 0 else "storage"
    elif kind in ("office", "tower"):
        for i, r in enumerate(live):
            if floor_index == 0 and i == 0:
                r.kind = "lobby"
            elif r.area_m2 >= 60:
                r.kind = "office_open"
            elif r.area_m2 >= 25:
                r.kind = rng.choice(["office_open", "meeting_room", "office_open"])
            elif r.area_m2 >= 12:
                r.kind = rng.choice(["office_private", "meeting_room"])
            elif r.area_m2 >= 6:
                r.kind = rng.choice(["office_private", "break_room"])
            else:
                r.kind = "storage"
    elif kind == "shop":
        for i, r in enumerate(live):
            r.kind = "shop_floor" if (i == 0 or r.area_m2 >= 30) else "storage"
    elif kind == "warehouse":
        for i, r in enumerate(live):
            r.kind = "warehouse_floor" if (i == 0 or r.area_m2 >= 60) else ("workshop" if r.area_m2 >= 15 else "storage")
    elif kind == "hangar":
        for i, r in enumerate(live):
            r.kind = "hangar_floor" if (i == 0 or r.area_m2 >= 150) else ("workshop" if r.area_m2 >= 15 else "storage")
    elif kind in ("hq", "atc_tower"):
        for i, r in enumerate(live):
            if i == 0:
                r.kind = "control_room"
            elif r.area_m2 >= 24:
                r.kind = rng.choice(["briefing_room", "barracks", "control_room"])
            elif r.area_m2 >= 12:
                r.kind = rng.choice(["office_private", "locker_room", "barracks", "briefing_room"])
            else:
                r.kind = "storage"
    else:
        for r in live:
            r.kind = "storage"
    return rooms
