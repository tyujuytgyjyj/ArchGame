#!/usr/bin/env python3
"""Draws a .uiv dump (tools/uipreview) to PNG with the real font atlas (src/ui/UiFont.h).
Software rasteriser: triangles with bilinear atlas lookups and alpha blending over a neutral
dusk-grey backdrop standing in for the 3D scene. Usage: render.py <UiFont.h> <in.uiv> <out.png>"""
import re, struct, sys
import numpy as np
from PIL import Image

hdr, src, out = sys.argv[1], sys.argv[2], sys.argv[3]
text = open(hdr).read()
aw = int(re.search(r'kUiFontAtlasW = (\d+)', text).group(1)); ah = int(re.search(r'kUiFontAtlasH = (\d+)', text).group(1))
atlas = np.array([int(v) for v in re.findall(r'\d+', text[text.index('kUiFontAtlas[] = {'):])[0:aw * ah]], dtype=np.float32).reshape(ah, aw) / 255.0
data = open(src, 'rb').read()
W, H, n = struct.unpack_from('<III', data, 0)
verts = np.frombuffer(data, dtype=np.dtype([('x', '<f4'), ('y', '<f4'), ('u', '<f4'), ('v', '<f4'), ('c', '<u4')]), count=n, offset=12)
yy = np.linspace(0, 1, H)[:, None]
img = np.zeros((H, W, 3), np.float32)
img[:] = (np.array([0.20, 0.22, 0.25]) * (1 - yy) + np.array([0.08, 0.085, 0.09]) * yy)[:, None, :].reshape(H, 1, 3)
def sample(u, v):
    x = np.clip(u * aw - 0.5, 0, aw - 1.001); y = np.clip(v * ah - 0.5, 0, ah - 1.001)
    x0 = x.astype(int); y0 = y.astype(int); fx = x - x0; fy = y - y0
    a = atlas[y0, x0] * (1 - fx) + atlas[y0, x0 + 1] * fx
    b = atlas[y0 + 1, x0] * (1 - fx) + atlas[y0 + 1, x0 + 1] * fx
    return a * (1 - fy) + b * fy
for t in range(0, n - 2, 3):
    tri = verts[t:t + 3]
    xs = tri['x']; ys = tri['y']
    x0, x1 = int(max(0, np.floor(xs.min()))), int(min(W - 1, np.ceil(xs.max())))
    y0, y1 = int(max(0, np.floor(ys.min()))), int(min(H - 1, np.ceil(ys.max())))
    if x1 < x0 or y1 < y0: continue
    px, py = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
    (ax, bx, cx), (ay, by, cy) = xs, ys
    d = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
    if abs(d) < 1e-9: continue
    l0 = ((by - cy) * (px - cx) + (cx - bx) * (py - cy)) / d
    l1 = ((cy - ay) * (px - cx) + (ax - cx) * (py - cy)) / d
    l2 = 1 - l0 - l1
    m = (l0 >= -1e-4) & (l1 >= -1e-4) & (l2 >= -1e-4)
    if not m.any(): continue
    u = l0 * tri['u'][0] + l1 * tri['u'][1] + l2 * tri['u'][2]
    v = l0 * tri['v'][0] + l1 * tri['v'][1] + l2 * tri['v'][2]
    c = int(tri['c'][0])
    col = np.array([(c & 255), (c >> 8) & 255, (c >> 16) & 255], np.float32) / 255.0
    a = ((c >> 24) & 255) / 255.0 * sample(u, v) * m
    reg = img[y0:y1 + 1, x0:x1 + 1]
    reg[:] = reg * (1 - a[..., None]) + col * a[..., None]
import os
logo_sidecar = src[:-4] + '.logos'
if os.path.exists(logo_sidecar):
    logo_path = '/working_dir/c_1f23f37a1d6cfc51/artifacts/file_generation/ttl=63d/output/SINK_logo_transparent.png'
    if os.path.exists(logo_path):
        limg = Image.open(logo_path).convert('RGBA')
        bb = limg.getbbox()
        if bb: limg = limg.crop(bb)
        base = Image.fromarray((np.clip(img, 0, 1) * 255).astype(np.uint8)).convert('RGBA')
        for line in open(logo_sidecar):
            lx, ly, lw, lh, la = map(float, line.split())
            rw, rh = max(1, int(round(lw))), max(1, int(round(lh)))
            scaled = limg.resize((rw, rh), Image.LANCZOS)
            if la < 0.999:
                arr = np.array(scaled, dtype=np.float32)
                arr[..., 3] *= la
                scaled = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8), 'RGBA')
            base.alpha_composite(scaled, (int(round(lx)), int(round(ly))))
        base.convert('RGB').save(out)
        print('wrote', out, '(with SINK logo)')
        sys.exit(0)
Image.fromarray((np.clip(img, 0, 1) ** (1 / 1.0) * 255).astype(np.uint8)).save(out)
print('wrote', out)
