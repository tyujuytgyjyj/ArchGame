"""Contact sheets: one labelled isometric tile per asset (variant 0 by default)."""
import numpy as np

import analysis as AN
import palette as PL
import render as R

TW, TH, COLS = 224, 176, 6


def tile(b, tw=TW, th=TH):
    t = np.full((th, tw, 3), 244, dtype=np.uint8)
    t[0, :] = 214; t[:, 0] = 214
    s = R.fit_scale(b.a, tw - 12, th - 46, max_scale=7, min_scale=2)
    img = R.render_iso(b.a, scale=s, pad=3)
    x = max(0, (tw - img.shape[1]) // 2)
    y = max(0, (th - 40 - img.shape[0]) // 2 + 2)
    R.paste(t, img, x, y)
    sy, sz, sx = b.a.shape
    R.text(t, 4, th - 38, b.name[:27], (10, 10, 10))
    R.text(t, 4, th - 27, f"{sz*0.125:.2f}x{sy*0.125:.2f}x{sx*0.125:.2f}m", (70, 70, 70))
    R.text(t, 4, th - 16, f"{int(np.count_nonzero(b.a))}vx {AN.mass_kg(b.a,'ext'):.0f}kg", (70, 70, 70))
    return t


def sheet(builts, path, per_page=30, cols=COLS):
    pages = []
    for p0 in range(0, len(builts), per_page):
        chunk = builts[p0:p0 + per_page]
        rows = (len(chunk) + cols - 1) // cols
        img = np.full((rows * TH, cols * TW, 3), 244, dtype=np.uint8)
        for i, b in enumerate(chunk):
            r, c = divmod(i, cols)
            R.paste(img, tile(b), c * TW, r * TH)
        pages.append(img)
    out = []
    for i, im in enumerate(pages):
        pth = path.replace(".png", f"_{i+1}.png") if len(pages) > 1 else path
        R.write_png(pth, im)
        out.append(pth)
    return out
