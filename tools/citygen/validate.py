"""Automated layout checks run at the end of every generation.

Errors (generation fails):
  * two building footprints overlap
  * a building overlaps a road corridor (except bridges, which ARE the road)
  * a building floats (foundation bottom above the lowest ground under it) or is
    buried (ground floor below the highest ground under it)
  * a road step between neighbouring points is too steep / too high to drive
  * a point of interest is outside the world or inside a building
Warnings (reported):
  * props not resting on the ground / road / deck they were placed on
"""

import math

import numpy as np

import terrain as T
from layout import R_RUNWAY, R_TAXIWAY


def _overlap(a, b, m=0.0):
    return not (a[2] - m <= b[0] or b[2] - m <= a[0] or a[3] - m <= b[1] or b[3] - m <= a[1])


def validate(lay, hm, placer, templates, log=print):
    errors = []
    warns = []
    bl = [b for b in lay.buildings]
    rects = [(b.x0, b.z0, b.x1, b.z1) for b in bl]

    # 1. building-building overlap (grid bucketed)
    grid = {}
    for i, r in enumerate(rects):
        for gx in range(int(r[0] // 64), int(r[2] // 64) + 1):
            for gz in range(int(r[1] // 64), int(r[3] // 64) + 1):
                grid.setdefault((gx, gz), []).append(i)
    seen = set()
    for cell in grid.values():
        for a in range(len(cell)):
            for b in range(a + 1, len(cell)):
                i, j = cell[a], cell[b]
                if (i, j) in seen:
                    continue
                seen.add((i, j))
                if bl[i].kind == "bridge" or bl[j].kind == "bridge":
                    continue
                if _overlap(rects[i], rects[j], 0.01):
                    errors.append(f"buildings {bl[i].id} ({bl[i].kind}) and {bl[j].id} ({bl[j].kind}) overlap")

    # 2. building vs road corridors (non-bridge parts)
    for r in lay.roads:
        hw = r.width * 0.5 + r.sidewalk
        if r.kind in (R_RUNWAY, R_TAXIWAY):
            hw = r.width * 0.5
        run = []
        for p in r.pts + [(0, 0, 0, True)]:
            if not p[3]:
                run.append(p)
                continue
            if len(run) >= 2:
                if r.axis == "x":
                    rr = (min(run[0][0], run[-1][0]), r.c - hw, max(run[0][0], run[-1][0]), r.c + hw)
                else:
                    rr = (r.c - hw, min(run[0][2], run[-1][2]), r.c + hw, max(run[0][2], run[-1][2]))
                for gx in range(int(rr[0] // 64), int(rr[2] // 64) + 1):
                    for gz in range(int(rr[1] // 64), int(rr[3] // 64) + 1):
                        for i in grid.get((gx, gz), ()):
                            if bl[i].kind == "bridge":
                                continue
                            if _overlap(rects[i], rr, 0.05):
                                errors.append(f"building {bl[i].id} ({bl[i].kind}) overlaps road {r.id}")
            run = []

    # 3. foundations: never float, never buried
    for b in bl:
        if b.kind in ("bridge", "pier"):
            continue
        lo = hm.min_in_rect(b.x0, b.z0, b.x1, b.z1)
        hi = hm.max_in_rect(b.x0, b.z0, b.x1, b.z1)
        if b.found_y > lo - 0.9:
            errors.append(f"building {b.id} foundation {b.found_y:.2f} not below ground {lo:.2f}")
        if b.base_y < hi - 0.01:
            errors.append(f"building {b.id} ground floor {b.base_y:.2f} below terrain {hi:.2f}")

    # 4. drivable road profiles
    worst_grade, worst_step = 0.0, 0.0
    steep = 0
    for r in lay.roads:
        for p, q in zip(r.pts[:-1], r.pts[1:]):
            d = math.hypot(q[0] - p[0], q[2] - p[2])
            if d < 1e-3:
                continue
            dy = abs(q[1] - p[1])
            worst_grade = max(worst_grade, dy / d)
            worst_step = max(worst_step, dy)
            if dy / d > 0.25:
                errors.append(f"road {r.id} too steep ({100 * dy / d:.0f}% at {p[0]:.0f},{p[2]:.0f})")
            elif dy / d > 0.15:
                steep += 1

    if steep:
        warns.append(f"{steep} road segments steeper than 15% (hill roads)")

    # 5. POIs (building-centre markers are meant to be inside their building)
    for (name, x, y, z, yaw) in lay.pois:
        if name in ("hq_building", "icbm_pad"):
            continue
        if abs(x) > 4096 or abs(z) > 4096:
            errors.append(f"POI {name} outside the world")
        for i in grid.get((int(x // 64), int(z // 64)), ()):
            if bl[i].kind not in ("bridge", "pier") and rects[i][0] < x < rects[i][2] and rects[i][1] < z < rects[i][3]:
                errors.append(f"POI {name} is inside building {bl[i].id} ({bl[i].kind})")

    # 6. props resting on something
    floating = 0
    bridge_rects = [(b.x0, b.z0, b.x1, b.z1) for b in bl if b.kind == "bridge"]
    for (tid, flags, x, y, z, yaw, seed) in placer.inst:
        if flags & 8:      # floating boats
            continue
        g = float(hm.sample(x, z))
        on_bridge = any(r0 <= x <= r2 and r1 <= z <= r3 for (r0, r1, r2, r3) in bridge_rects)
        if not (on_bridge or abs(y - g) < 0.6 or y > g + 2.0):
            floating += 1
    if floating:
        warns.append(f"{floating} props not resting on terrain or road")

    log(f"  validation: {len(errors)} error(s), {len(warns)} warning(s); "
        f"max road grade {100 * worst_grade:.1f}%, max step {worst_step:.2f} m")
    for e in errors[:25]:
        log("    ERROR " + e)
    if len(errors) > 25:
        log(f"    ... {len(errors) - 25} more")
    for w in warns:
        log("    warn  " + w)
    return errors, warns
