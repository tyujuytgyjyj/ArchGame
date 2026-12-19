"""Compose a furnished room as a voxel scene (12.5 cm) for the software renderer."""
import numpy as np

import palette as PL
import registry as RG
import assets_all  # noqa: F401

_cache = {}


def template(name):
    if name not in _cache:
        aid, k = name.rsplit("_v", 1)
        _cache[name] = RG.build(RG.ASSETS[aid], int(k)).a
    return _cache[name]


def rotate(a, yaw):
    if yaw == 0:
        return a
    if yaw == 90:
        return a.transpose(0, 2, 1)[:, ::-1, :]
    if yaw == 180:
        return a[:, ::-1, ::-1]
    return a.transpose(0, 2, 1)[:, :, ::-1]


WALL_T = 2


def compose(items, rx, rz, clear, doors=(), walls=True, floor="wood_light_1", wall="plaster_white_1"):
    off = WALL_T if walls else 0
    H = clear + 2
    g = np.zeros((H, rz + off + 1, rx + off + 1), dtype=np.uint8)
    g[0, :, :] = PL.IDX[floor]
    if walls:
        g[1:clear + 1, :, :off] = PL.IDX[wall]
        g[1:clear + 1, :off, :] = PL.IDX[wall]
    for it in items:
        a = rotate(template(it["template"]), it["yaw"])
        sy, sz, sx = a.shape
        y0 = 1 + it["y"]
        x0, z0 = off + it["x"], off + it["z"]
        sub = g[y0:y0 + sy, z0:z0 + sz, x0:x0 + sx]
        a = a[:sub.shape[0], :sub.shape[1], :sub.shape[2]]
        m = a > 0
        sub[m] = a[m]
    for d in doors:                       # d: dict(side, a0, a1) in voxels along that wall; only W and N are visible
        if not walls:
            continue
        if d["side"] == "W":
            g[1:19, d["a0"] + off:d["a1"] + off, :off] = 0
        elif d["side"] == "N":
            g[1:19, :off, d["a0"] + off:d["a1"] + off] = 0
    return g
