"""Tiny software renderer (numpy only): isometric + top-down voxel views, text, PNG writer.
These previews are the pack's own renders, NOT screenshots from the game engine."""
import struct
import zlib

import numpy as np

import palette as PL
from font8x8 import FONT

_RGB = np.zeros((256, 3), dtype=np.float32)
_EMIS = np.zeros(256, dtype=np.float32)
_TRANSL = np.zeros(256, dtype=bool)
for _i, _e in enumerate(PL.PAL):
    _RGB[_i] = _e[2]
    _EMIS[_i] = _e[3] / 255.0
    _TRANSL[_i] = bool(_e[5] & 1)

SHADE = np.array([0.0, 1.0, 0.80, 0.62], dtype=np.float32)   # none, top, +x face, +z face


def write_png(path, img):
    img = np.ascontiguousarray(img.astype(np.uint8))
    h, w, _ = img.shape
    raw = b"".join(b"\x00" + img[y].tobytes() for y in range(h))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def text(img, x, y, s, color=(20, 20, 20), scale=1):
    for ci, ch in enumerate(s):
        g = FONT[ord(ch) & 127]
        for r in range(8):
            bits = g[r]
            for b in range(8):
                if bits >> b & 1:
                    yy, xx = y + r * scale, x + (ci * 8 + b) * scale
                    if 0 <= yy < img.shape[0] - scale and 0 <= xx < img.shape[1] - scale:
                        img[yy:yy + scale, xx:xx + scale] = color


def _sprite(s):
    """Isometric cube sprite for scale s: (region map, w, h). 1 top, 2 left (+x) face, 3 right (+z) face."""
    w = int(round(2 * 0.866 * s)) + 1
    h = int(round(2 * s)) + 1
    reg = np.zeros((h, w), dtype=np.int8)
    cxp = w / 2.0
    for yy in range(h):
        for xx in range(w):
            px, py = xx + 0.5 - cxp, yy + 0.5
            ax = abs(px) / (0.866 * s)
            if ax > 1.0:
                continue
            if ax + abs(py - 0.5 * s) / (0.5 * s) <= 1.0:
                reg[yy, xx] = 1
            elif s - 0.5 * s * ax <= py <= 2 * s - 0.5 * s * ax:
                reg[yy, xx] = 2 if px < 0 else 3
    return reg, w, h


def render_iso(grid, scale=4, bg=(244, 242, 236), pad=6, margin_vox=0, yaw=0):
    """grid: [y, z, x] palette indices (ext palette). View from +x, +y, +z (we see fronts)."""
    g = np.asarray(grid)
    sy, sz, sx = g.shape
    solid = g > 0
    ex = np.zeros_like(solid)
    ex[:, :, :-1] |= solid[:, :, :-1] & ~solid[:, :, 1:]
    ex[:, :, -1] |= solid[:, :, -1]
    ex[:-1] |= solid[:-1] & ~solid[1:]
    ex[-1] |= solid[-1]
    ex[:, :-1, :] |= solid[:, :-1, :] & ~solid[:, 1:, :]
    ex[:, -1, :] |= solid[:, -1, :]
    ys, zs, xs = np.nonzero(ex)
    if len(ys) == 0:
        return np.full((16, 16, 3), bg, dtype=np.uint8)
    order = np.argsort(xs + zs + ys * 1.0, kind="stable")
    ys, zs, xs = ys[order], zs[order], xs[order]
    reg, sw, sh = _sprite(scale)
    cw, ch = 0.866 * scale, 0.5 * scale
    W = int((sx + sz) * cw) + sw + 2 * pad
    H = int((sx + sz) * ch + sy * scale * 1.0) + sh + 2 * pad
    img = np.empty((H, W, 3), dtype=np.float32)
    img[:] = bg
    mm = reg > 0
    shade = SHADE[reg]
    for x, y, z in zip(xs, ys, zs):
        sxp = int((z - x + sx) * cw) + pad
        syp = int((x + z) * ch + (sy - 1 - y) * scale) + pad
        pi = g[y, z, x]
        col = _RGB[pi]
        e = _EMIS[pi]
        sub = img[syp:syp + sh, sxp:sxp + sw]
        if sub.shape[:2] != (sh, sw):
            continue
        c = col[None, None, :] * shade[:, :, None]
        if e > 0:
            c = c * (1 - 0.5 * e) + 255 * 0.5 * e
        if _TRANSL[pi]:
            sub[mm] = sub[mm] * 0.4 + c[mm] * 0.6
        else:
            sub[mm] = c[mm]
    return np.clip(img, 0, 255).astype(np.uint8)


def render_top(grid, scale=6, bg=(244, 242, 236)):
    g = np.asarray(grid)
    sy, sz, sx = g.shape
    solid = g > 0
    hi = np.where(solid.any(axis=0), sy - 1 - np.argmax(solid[::-1], axis=0), -1)       # [z, x]
    img = np.empty((sz * scale, sx * scale, 3), dtype=np.float32)
    img[:] = bg
    for z in range(sz):
        for x in range(sx):
            y = hi[z, x]
            if y < 0:
                continue
            col = _RGB[g[y, z, x]] * (0.65 + 0.35 * (y + 1) / sy)
            img[z * scale:(z + 1) * scale, x * scale:(x + 1) * scale] = col
    return np.clip(img, 0, 255).astype(np.uint8)


def fit_scale(grid, max_w, max_h, max_scale=8, min_scale=2):
    sy, sz, sx = grid.shape
    for s in range(max_scale, min_scale - 1, -1):
        W = (sx + sz) * 0.866 * s + 2 * s
        H = (sx + sz) * 0.5 * s + sy * s + 2 * s
        if W <= max_w and H <= max_h:
            return s
    return min_scale


def paste(canvas, img, x, y):
    h, w = img.shape[:2]
    H, W = canvas.shape[:2]
    h2, w2 = min(h, H - y), min(w, W - x)
    if h2 > 0 and w2 > 0 and x >= 0 and y >= 0:
        canvas[y:y + h2, x:x + w2] = img[:h2, :w2]
