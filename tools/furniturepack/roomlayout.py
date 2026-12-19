"""Reference room furnisher: catalog + placement rules -> placement list. numpy-free, deterministic per seed.

Room-local coordinates are 12.5 cm voxels, X right, Z down; the room rectangle is the FREE floor area
(walls are outside it). yaw follows the engine: template +x (the asset front) maps to (cos yaw, -sin yaw), so
  yaw 0   front -> +X (back at west wall X=0)      yaw 90  front -> -Z (back at south wall Z=RZ)
  yaw 180 front -> -X (back at east wall X=RX)     yaw 270 front -> +Z (back at north wall Z=0)
Every placement stores the rotated footprint's minimum corner (x, z); the engine pivot (footprint centre) is
(x + ex/2, z + ez/2).
"""
import json
import math
import random

import numpy as np

CELL = 0.125
WALL_YAW = {"W": 0, "S": 90, "E": 180, "N": 270}

ALIASES = {
    "desk": {"desk", "table"}, "workstation": {"desk", "table"}, "coffee_table": {"table"},
    "dining_table": {"table"}, "meeting_table": {"table"}, "kitchen_table": {"table"}, "map_table": {"table"},
    "display_table": {"table"}, "kitchen_unit": {"counter"}, "counter": {"counter"}, "console": {"console", "desk", "table"},
    "tv_stand": {"tv_stand"}, "dresser": {"dresser"}, "sideboard": {"sideboard"}, "nightstand": {"nightstand"},
    "cabinet": {"cabinet"}, "bookshelf": {"shelf"}, "wall_shelf": {"shelf"}, "gondola": {"shelf"},
    "pallet": {"pallet"}, "crate": {"crate"}, "box": {"box"}, "bed": {"bed"}, "cart": {"shopping_cart"},
}


class Catalog:
    def __init__(self, path):
        d = json.load(open(path))
        self.raw = d
        self.assets = {a["id"]: a for a in d["assets"]}
        self.var = {}
        for v in d["variants"]:
            self.var.setdefault(v["asset_id"], []).append(v)
        for k in self.var:
            self.var[k].sort(key=lambda v: v["variant"])

    def classes(self, aid):
        a = self.assets[aid]
        s = {aid, a["group"], a["category"]}
        for k in list(s):
            s |= ALIASES.get(k, set())
        return s

    def pick(self, aid, rng, k=None):
        vs = self.var[aid]
        return vs[rng.randrange(len(vs))] if k is None else vs[k % len(vs)]


class Placement(dict):
    """dict with: asset, template, x, z, ex, ez, yaw, y, h, kind, parent, layer"""


def _ov(a0, a1, b0, b1):
    return a0 < b1 and b0 < a1


def _erode(m, r):
    out = m.copy()
    for _ in range(r):
        p = np.pad(out, 1, constant_values=False)
        o = out.copy()
        for dz in (-1, 0, 1):
            for dx in (-1, 0, 1):
                o &= p[1 + dz:1 + dz + out.shape[0], 1 + dx:1 + dx + out.shape[1]]
        out = o
    return out


def _reach(m, seeds):
    seen = np.zeros_like(m)
    st = [s for s in seeds if m[s]]
    for s in st:
        seen[s] = True
    while st:
        z, x = st.pop()
        for dz, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            nz, nx = z + dz, x + dx
            if 0 <= nz < m.shape[0] and 0 <= nx < m.shape[1] and m[nz, nx] and not seen[nz, nx]:
                seen[nz, nx] = True
                st.append((nz, nx))
    return seen


class Furnisher:
    def __init__(self, cat, rx, rz, clear, keepouts=(), rng=None, room_type=""):
        self.cat, self.rx, self.rz, self.clear = cat, rx, rz, clear
        self.rng = rng or random.Random(0)
        self.keep = [tuple(k) for k in keepouts]           # (x0, z0, x1, z1) in voxels, floor level
        self.items = []
        self.boxes = []          # (x0, z0, x1, z1, y0, y1, idx)
        self.reserved = []       # (x0, z0, x1, z1, idx) clearance rectangles
        self.room_type = room_type

    # -------------------------------------------------------------- geometry --
    @staticmethod
    def extent(v, yaw):
        sx, sz = v["size_vox"]["x_depth"], v["size_vox"]["z_width"]
        return (sx, sz) if yaw in (0, 180) else (sz, sx)

    def _clear_rect(self, spec, x, z, ex, ez, yaw):
        c = int(round(spec["placement"]["clearance_front_cm"] / 12.5))
        if c <= 0:
            return None
        if yaw == 0:
            return (x + ex, z, x + ex + c, z + ez)
        if yaw == 180:
            return (x - c, z, x, z + ez)
        if yaw == 90:
            return (x, z - c, x + ex, z)
        return (x, z + ez, x + ex, z + ez + c)

    def _inside(self, x0, z0, x1, z1):
        return x0 >= 0 and z0 >= 0 and x1 <= self.rx and z1 <= self.rz

    def free_box(self, x0, z0, x1, z1, y0, y1, ignore=(), floor_item=True):
        if not self._inside(x0, z0, x1, z1):
            return False
        for b in self.boxes:
            if b[6] in ignore:
                continue
            if _ov(x0, x1, b[0], b[2]) and _ov(z0, z1, b[1], b[3]) and _ov(y0, y1, b[4], b[5]):
                return False
        if floor_item and y0 < 18:
            for k in self.keep:
                if _ov(x0, x1, k[0], k[2]) and _ov(z0, z1, k[1], k[3]):
                    return False
        return True

    def clear_ok(self, rect, ignore=()):
        if rect is None:
            return True
        x0, z0, x1, z1 = rect
        cx0, cz0, cx1, cz1 = max(0, x0), max(0, z0), min(self.rx, x1), min(self.rz, z1)
        full = max(1, (x1 - x0) * (z1 - z0))
        if cx1 <= cx0 or cz1 <= cz0 or (cx1 - cx0) * (cz1 - cz0) < 0.8 * full:
            return False
        for b in self.boxes:
            if b[6] in ignore or b[4] >= 14:
                continue
            if _ov(cx0, cx1, b[0], b[2]) and _ov(cz0, cz1, b[1], b[3]):
                return False
        return True

    # -------------------------------------------------------------- placing --
    def _commit(self, aid, v, x, z, yaw, y, kind, parent=-1, layer=False):
        spec = self.cat.assets[aid]
        ex, ez = self.extent(v, yaw)
        h = v["height_vox"]
        idx = len(self.items)
        p = Placement(asset=aid, template=v["name"], x=int(x), z=int(z), ex=ex, ez=ez, yaw=yaw, y=int(y), h=h,
                      kind=kind, parent=parent, layer=layer)
        self.items.append(p)
        if not layer:
            self.boxes.append((x, z, x + ex, z + ez, y, y + h, idx))
            if kind == "floor":
                r = self._clear_rect(spec, x, z, ex, ez, yaw)
                if r:
                    self.reserved.append(r + (idx,))
        return idx

    def _ok_floor(self, aid, v, x, z, yaw, layer=False, tucked_into=None):
        """tucked_into: index of an item (table/desk) this asset is allowed to sit in front of: its own front clearance
        (chairs) and the other item's reserved clearance are not counted against it."""
        spec = self.cat.assets[aid]
        ex, ez = self.extent(v, yaw)
        if not layer and not self.free_box(x, z, x + ex, z + ez, 0, v["height_vox"]):
            return False
        if layer and not self._inside(x, z, x + ex, z + ez):
            return False
        if not layer:
            # not inside another item's reserved clearance (rugs/low things excepted)
            for r in self.reserved:
                if r[4] == tucked_into:
                    continue
                if _ov(x, x + ex, r[0], r[2]) and _ov(z, z + ez, r[1], r[3]) and v["height_vox"] > 2:
                    return False
        if tucked_into is not None:
            return True
        return self.clear_ok(self._clear_rect(spec, x, z, ex, ez, yaw))

    def wall_candidates(self, aid, v, walls="WSEN", corner=False):
        out = []
        for w in walls:
            yaw = WALL_YAW[w]
            ex, ez = self.extent(v, yaw)
            if w in "WE":
                x = 0 if w == "W" else self.rx - ex
                rng_ = range(0, self.rz - ez + 1)
                cand = [(x, z, yaw, z, self.rz - ez - z, w) for z in rng_]
            else:
                z = 0 if w == "N" else self.rz - ez
                rng_ = range(0, self.rx - ex + 1)
                cand = [(x, z, yaw, x, self.rx - ex - x, w) for x in rng_]
            for (x, z, yw, a, b, wl) in cand:
                if corner and a != 0 and b != 0:
                    continue
                if self._ok_floor(aid, v, x, z, yw):
                    out.append((x, z, yw, a, b, wl))
        return out

    def add_wall(self, aid, walls="WSEN", opposite=None, near=None, corner=False, k=None, prefer_door=False):
        spec = self.cat.assets[aid]
        v = self.cat.pick(aid, self.rng, k)
        cands = self.wall_candidates(aid, v, walls, corner=corner or spec["placement"]["corner"])
        if not cands:
            return None
        best, bs = None, -1e9
        for (x, z, yaw, a, b, wl) in cands:
            s = self.rng.random()
            if min(a, b) == 0:
                s += 0.4
            if opposite is not None:
                ow = self.items[opposite]["_wall"] if "_wall" in self.items[opposite] else None
                if ow and {ow, wl} in ({"W", "E"}, {"N", "S"}):
                    s += 2.0
            if near is not None:
                n = self.items[near]
                d = abs((x + 0) - n["x"]) + abs(z - n["z"])
                s += max(0.0, 1.5 - d / 20.0)
            if prefer_door and self.keep:
                kx = sum((k[0] + k[2]) / 2 for k in self.keep) / len(self.keep)
                kz = sum((k[1] + k[3]) / 2 for k in self.keep) / len(self.keep)
                s += 1.0 / (1.0 + (abs(x - kx) + abs(z - kz)) / 12.0)
            if s > bs:
                best, bs = (x, z, yaw, wl), s
        x, z, yaw, wl = best
        i = self._commit(aid, v, x, z, yaw, 0, "floor")
        self.items[i]["_wall"] = wl
        return i

    def add_free(self, aid, yaws=(0, 90, 180, 270), margin=2, tries=160, near_xz=None, k=None, layer=False):
        v = self.cat.pick(aid, self.rng, k)
        best, bd = None, 1e9
        for _ in range(tries):
            yaw = self.rng.choice(yaws)
            ex, ez = self.extent(v, yaw)
            if self.rx - ex - margin < margin or self.rz - ez - margin < margin:
                continue
            x = self.rng.randint(margin, self.rx - ex - margin)
            z = self.rng.randint(margin, self.rz - ez - margin)
            if not self._ok_floor(aid, v, x, z, yaw, layer):
                continue
            d = 0 if near_xz is None else abs(x + ex / 2 - near_xz[0]) + abs(z + ez / 2 - near_xz[1])
            if near_xz is None:
                best = (x, z, yaw)
                break
            if d < bd:
                best, bd = (x, z, yaw), d
        if best is None:
            return None
        return self._commit(aid, v, best[0], best[1], best[2], 0, "floor", layer=layer)

    def add_at(self, aid, x, z, yaw, k=None, y=0, kind="floor", parent=-1, layer=False, check=True, tucked_into=None):
        v = self.cat.pick(aid, self.rng, k)
        if check:
            if kind == "floor" and not self._ok_floor(aid, v, x, z, yaw, layer, tucked_into):
                return None
        return self._commit(aid, v, x, z, yaw, y, kind, parent, layer)

    def add_on(self, aid, support, k=None, tries=24):
        """Place a small asset on the surface of a placed support item."""
        sp = self.items[support]
        sv = [v for v in self.cat.var[sp["asset"]] if v["name"] == sp["template"]][0]
        top = sv.get("surface_top_vox")
        if not top:
            return None
        v = self.cat.pick(aid, self.rng, k)
        yaw = self.rng.choice((0, 90, 180, 270))
        ex, ez = self.extent(v, yaw)
        if ex > sp["ex"] or ez > sp["ez"]:
            yaw = (yaw + 90) % 360
            ex, ez = self.extent(v, yaw)
        if ex > sp["ex"] or ez > sp["ez"]:
            return None
        y0 = sp["y"] + top
        if y0 + v["height_vox"] > self.clear:
            return None
        for _ in range(tries):
            x = self.rng.randint(sp["x"], sp["x"] + sp["ex"] - ex)
            z = self.rng.randint(sp["z"], sp["z"] + sp["ez"] - ez)
            if self.free_box(x, z, x + ex, z + ez, y0, y0 + v["height_vox"], floor_item=False):
                i = self._commit(aid, v, x, z, yaw, y0, "stack", support)
                return i
        return None

    def add_wallmount(self, aid, walls="WSEN", k=None, tries=40, above=None):
        spec = self.cat.assets[aid]
        v = self.cat.pick(aid, self.rng, k)
        y0 = int(round(spec["placement"]["mount_height_cm"] / 12.5))
        if y0 + v["height_vox"] > self.clear:
            return None
        for _ in range(tries):
            w = self.rng.choice(walls)
            yaw = WALL_YAW[w]
            ex, ez = self.extent(v, yaw)
            if w in "WE":
                x = 0 if w == "W" else self.rx - ex
                z = self.rng.randint(0, max(0, self.rz - ez))
            else:
                z = 0 if w == "N" else self.rz - ez
                x = self.rng.randint(0, max(0, self.rx - ex))
            if self.free_box(x, z, x + ex, z + ez, y0, y0 + v["height_vox"], floor_item=False) and \
                    not any(_ov(x, x + ex, k_[0], k_[2]) and _ov(z, z + ez, k_[1], k_[3]) and y0 < 18 for k_ in self.keep):
                i = self._commit(aid, v, x, z, yaw, y0, "wall")
                self.items[i]["_wall"] = w
                return i
        return None

    def add_ceiling(self, aid, x, z, k=None):
        v = self.cat.pick(aid, self.rng, k)
        ex, ez = self.extent(v, 0)
        x, z = int(x - ex // 2), int(z - ez // 2)
        y0 = self.clear - v["height_vox"]
        if self.free_box(x, z, x + ex, z + ez, y0, self.clear, floor_item=False):
            return self._commit(aid, v, x, z, 0, y0, "ceiling")
        return None

    def lights(self, aid, pitch=24):
        n = 0
        nx = max(1, self.rx // pitch)
        nz = max(1, self.rz // pitch)
        for i in range(nx):
            for j in range(nz):
                if self.add_ceiling(aid, (i + 0.5) * self.rx / nx, (j + 0.5) * self.rz / nz) is not None:
                    n += 1
        return n

    def around(self, table, chair_ids, per_side=None, margin=0):
        """Chairs on all sides of a placed table, facing it."""
        t = self.items[table]
        placed = []
        sides = [("W", 0), ("E", 180), ("N", 270), ("S", 90)]
        for side, yaw in sides:
            v = self.cat.pick(self.rng.choice(chair_ids), self.rng)
            aid = v["asset_id"]
            ex, ez = self.extent(v, yaw)
            if side in "WE":
                length, cw = t["ez"], ez
            else:
                length, cw = t["ex"], ex
            n = max(1, min(per_side if per_side else 9, length // (cw + 1)))
            if side in "NS" and length < 6 and per_side is None:
                n = 0 if length < cw else 1
            for j in range(n):
                off = int((length - n * cw) / (n + 1) * (j + 1) + j * cw) if n else 0
                if side == "W":
                    x, z = t["x"] - ex - margin, t["z"] + off
                elif side == "E":
                    x, z = t["x"] + t["ex"] + margin, t["z"] + off
                elif side == "N":
                    x, z = t["x"] + off, t["z"] - ez - margin
                else:
                    x, z = t["x"] + off, t["z"] + t["ez"] + margin
                i = self.add_at(aid, x, z, yaw, k=v["variant"], tucked_into=table)
                if i is not None:
                    placed.append(i)
        return placed

    def connected(self, keepouts, min_passage=5):
        """Are all door keepouts joined by a passage >= min_passage voxels wide (62 cm)?
        Returns (ok, walkable_pct, problems)."""
        g = np.ones((self.rz, self.rx), dtype=bool)
        for b in self.boxes:                       # only free-standing floor furniture blocks walking
            if b[4] < 15 and self.items[b[6]]["kind"] == "floor" and not self.items[b[6]].get("_dead"):
                g[b[1]:b[3], b[0]:b[2]] = False
        er = _erode(g, (min_passage - 1) // 2)
        problems, seeds = [], []
        for k in keepouts:
            zc, xc = (k[1] + k[3]) // 2, (k[0] + k[2]) // 2
            cells = [(z, x) for z in range(max(0, k[1]), min(self.rz, k[3])) for x in range(max(0, k[0]), min(self.rx, k[2])) if er[z, x]]
            if cells:
                seeds.append(min(cells, key=lambda c: abs(c[0] - zc) + abs(c[1] - xc)))
            else:
                problems.append("door keepout has no passage wide enough")
        ok, pct = not problems, 100.0
        if er.any() and seeds:
            seen = _reach(er, seeds[:1])
            pct = float(100.0 * seen.sum() / er.sum())
            if not all(seen[s] for s in seeds):
                ok = False
                problems.append("doors not connected by a 0.6 m passage")
        return ok, round(pct, 1), problems

    def remove(self, i):
        """Remove item i (and anything stacked on it)."""
        for j, it in enumerate(self.items):
            if j == i or it["parent"] == i:
                it["_dead"] = True
        dead = {j for j, it in enumerate(self.items) if it.get("_dead")}
        self.boxes = [b for b in self.boxes if b[6] not in dead]
        self.reserved = [r for r in self.reserved if r[4] not in dead]

    def repair_passages(self, keepouts, max_removals=40):
        """Greedy repair: while doors are not connected, drop the floor item whose removal helps (largest first)."""
        removed = 0
        while removed < max_removals:
            ok, _, _ = self.connected(keepouts)
            if ok:
                break
            cands = sorted((i for i, it in enumerate(self.items)
                            if not it.get("_dead") and it["kind"] == "floor" and not it.get("layer")),
                           key=lambda i: -self.items[i]["ex"] * self.items[i]["ez"])
            fixed = False
            for i in cands:
                saved = (list(self.boxes), list(self.reserved), [dict(it) for it in self.items])
                self.remove(i)
                if self.connected(keepouts)[0]:
                    fixed = True
                    break
                self.boxes, self.reserved = saved[0], saved[1]
                for it, old in zip(self.items, saved[2]):
                    it.clear(); it.update(old)
            if not fixed and cands:
                self.remove(cands[0])
            removed += 1
        return removed

    def compact(self):
        """Drop undone items and renumber stack parents."""
        keep = [i for i, it in enumerate(self.items) if not it.get("_dead")]
        remap = {old: new for new, old in enumerate(keep)}
        items = [self.items[i] for i in keep]
        for it in items:
            if it["parent"] >= 0:
                it["parent"] = remap.get(it["parent"], -1)
        self.items = items
        self.boxes = [(b[0], b[1], b[2], b[3], b[4], b[5], remap[b[6]]) for b in self.boxes if b[6] in remap]
        self.reserved = [(r[0], r[1], r[2], r[3], remap[r[4]]) for r in self.reserved if r[4] in remap]

    # ------------------------------------------------------------ analysis ---
    def free_cells(self):
        """Boolean grid [z][x]: True = floor cell not occupied by anything below 1.9 m."""
        g = [[True] * self.rx for _ in range(self.rz)]
        for b in self.boxes:
            if b[4] >= 15:
                continue
            for z in range(b[1], b[3]):
                for x in range(b[0], b[2]):
                    g[z][x] = False
        return g
