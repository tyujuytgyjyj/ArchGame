"""Preview images for checking generator output without the engine.

  * iso_render: isometric view of a voxel array (palette colors, simple lighting)
  * section:    cut-away slice through a building (shows floors, stairs, partitions)
  * map_render: top-down city map (terrain classes, roads, building footprints)

PNG writing uses only zlib, so no extra Python packages are needed.
"""

import struct
import zlib

import numpy as np

from materials import PALETTE


def write_png(path, img):
    img = np.ascontiguousarray(img.astype(np.uint8))
    h, w = img.shape[:2]
    raw = b"".join(b"\x00" + img[y].tobytes() for y in range(h))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 6)))
        f.write(chunk(b"IEND", b""))


PAL_RGB = np.array([e[2] for e in PALETTE] + [(255, 0, 255)] * (256 - len(PALETTE)), dtype=np.float32)


def raster_ops(ops):
    """Rasterize building-local ops into a dense [y, z, x] uint8 array (with offset)."""
    mn = ops[:, :3].min(axis=0)
    mx = ops[:, 3:6].max(axis=0)
    size = mx - mn
    arr = np.zeros((size[1], size[2], size[0]), dtype=np.uint8)
    o = ops.copy()
    o[:, 0:3] -= mn
    o[:, 3:6] -= mn
    for (x0, y0, z0, x1, y1, z1, v) in o:
        arr[y0:y1, z0:z1, x0:x1] = v
    return arr, mn


def iso_render(arr, scale=2, bg=(26, 30, 38), max_px=1800):
    ny, nz, nx = arr.shape
    ys, zs, xs = np.nonzero(arr)
    if len(xs) == 0:
        return np.zeros((8, 8, 3), np.uint8)
    vals = arr[ys, zs, xs]
    # exposure for shading: top / +x / +z faces
    up = np.ones(len(xs), bool)
    inside = ys + 1 < ny
    up[inside] = arr[ys[inside] + 1, zs[inside], xs[inside]] == 0
    px = np.ones(len(xs), bool)
    inside = xs + 1 < nx
    px[inside] = arr[ys[inside], zs[inside], xs[inside] + 1] == 0
    vis = up | px
    pz = np.ones(len(xs), bool)
    inside = zs + 1 < nz
    pz[inside] = arr[ys[inside], zs[inside] + 1, xs[inside]] == 0
    vis |= pz
    xs, ys, zs, vals, up, px = xs[vis], ys[vis], zs[vis], vals[vis], up[vis], px[vis]
    s = scale
    while (nx + nz) * s > max_px and s > 1:
        s -= 1
    sx = ((xs - zs) + nz) * s
    sy = ((xs + zs) * s) // 2 - ys * s + ny * s
    depth = xs + zs + ys
    W = (nx + nz) * s + s + 2
    H = (ny * s + (nx + nz) * s // 2) + s + 2
    col = PAL_RGB[vals] * np.where(up, 1.0, np.where(px, 0.78, 0.6))[:, None]
    order = np.argsort(depth, kind="stable")
    img = np.zeros((H, W, 3), np.float32)
    img[:] = bg
    for dy in range(s):
        for dx in range(s):
            yy = np.clip(sy[order] + dy, 0, H - 1)
            xx = np.clip(sx[order] + dx, 0, W - 1)
            img[yy, xx] = col[order]
    return np.clip(img, 0, 255).astype(np.uint8)


def section(arr, axis="z", idx=None, scale=3):
    ny, nz, nx = arr.shape
    if axis == "z":
        idx = nz // 2 if idx is None else idx
        sl = arr[:, idx, :]
    else:
        idx = nx // 2 if idx is None else idx
        sl = arr[:, :, idx]
    img = PAL_RGB[sl][::-1]
    img[sl[::-1] == 0] = (235, 240, 245)
    return np.repeat(np.repeat(img, scale, 0), scale, 1).astype(np.uint8)


SURF_RGB = {0: (88, 130, 64), 1: (222, 202, 150), 2: (120, 116, 110), 3: (130, 104, 72), 4: (46, 86, 44),
            5: (62, 64, 68), 6: (170, 168, 160), 7: (40, 90, 140), 8: (50, 110, 150), 9: (96, 160, 70),
            10: (190, 186, 176), 11: (48, 50, 54), 12: (170, 170, 110)}


def map_render(hm, lay, px=2048):
    step = (hm.N - 1) // px
    surf = hm.surf[::step, ::step][:px, :px]
    h = hm.h[::step, ::step][:px, :px]
    img = np.zeros(surf.shape + (3,), np.float32)
    for k, c in SURF_RGB.items():
        img[surf == k] = c
    gz, gx = np.gradient(h)
    shade = np.clip(1.0 + (gx - gz) * 0.25, 0.6, 1.3)
    img *= shade[..., None]
    sea = h < 0.0
    img[sea] = img[sea] * 0.35 + np.array([20, 90, 150]) * 0.65
    cell = hm.SPACING * step
    kind_rgb = {"tower": (60, 120, 200), "office": (150, 150, 170), "apartment": (200, 140, 110),
                "house": (230, 200, 160), "shop": (230, 120, 160), "warehouse": (140, 140, 140),
                "bridge": (200, 200, 200), "pier": (160, 110, 60)}
    for b in lay.buildings:
        i0 = int((b.x0 - hm.ORIGIN) / cell)
        i1 = max(i0 + 1, int((b.x1 - hm.ORIGIN) / cell))
        j0 = int((b.z0 - hm.ORIGIN) / cell)
        j1 = max(j0 + 1, int((b.z1 - hm.ORIGIN) / cell))
        img[j0:j1, i0:i1] = kind_rgb.get(b.kind, (255, 60, 60))
    return np.clip(img, 0, 255).astype(np.uint8)
