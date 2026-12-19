#!/usr/bin/env python3
"""Rasterize the UI dumps written by `uipreview` to PNG without a GPU.

    uiraster must be built first:  gcc -O3 -march=native -o uiraster tools/uipreview/raster.c -lm
    python3 tools/uipreview/render2.py <dumpDir> <outDir> [--raster path/to/uiraster] [--backdrop 0|1|2]

Every PNG is a software rasterization of the UI layer exactly as the game's Ui class emitted it (triangle list +
image quads, sampling the real font atlas and logo texture). It is NOT a GPU capture: there is no 3D scene
behind it (the backdrop is a flat placeholder gradient) and the OOBE 3D images are not drawn. A caption saying
so is stamped into each file so the pictures cannot be mistaken for in-game screenshots.
"""
import argparse, glob, os, subprocess, sys
from PIL import Image, ImageDraw, ImageFont

ap = argparse.ArgumentParser()
ap.add_argument("dump_dir")
ap.add_argument("out_dir")
ap.add_argument("--raster", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "uiraster"))
ap.add_argument("--backdrop", type=int, default=0)
ap.add_argument("--no-caption", action="store_true")
a = ap.parse_args()
os.makedirs(a.out_dir, exist_ok=True)
atlas, logo = os.path.join(a.dump_dir, "atlas.r8"), os.path.join(a.dump_dir, "logo.rgba")
if not (os.path.exists(atlas) and os.path.exists(logo)):
    sys.exit("atlas.r8 / logo.rgba missing: run the current uipreview first")
n = 0
for uiv in sorted(glob.glob(os.path.join(a.dump_dir, "*.uiv"))):
    name = os.path.splitext(os.path.basename(uiv))[0]
    side = os.path.join(a.dump_dir, name + ".logos")
    ppm = os.path.join(a.out_dir, name + ".ppm")
    r = subprocess.run([a.raster, atlas, logo, uiv, side if os.path.exists(side) else "-", ppm, str(a.backdrop)])
    if r.returncode:
        print("raster failed for", name, r.returncode); continue
    im = Image.open(ppm).convert("RGB")
    os.remove(ppm)
    if not a.no_caption:
        d = ImageDraw.Draw(im)
        try:
            f = ImageFont.truetype("DejaVuSans.ttf", max(9, im.height // 80))
        except Exception:
            f = ImageFont.load_default()
        t = "UI layer only - software rasterization of the game's UI vertex output (not a GPU capture, placeholder backdrop)"
        d.text((8, im.height - f.size - 6), t, fill=(235, 235, 235), font=f, stroke_width=1, stroke_fill=(0, 0, 0))
    im.save(os.path.join(a.out_dir, name + ".png"))
    n += 1
print("rendered", n, "images to", a.out_dir)
