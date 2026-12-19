#!/usr/bin/env python3
"""
SINK Engine — Dedicated 4K Photogrammetry Sand Pack Builder (AGSD BC7)
Downloads 4K CC0 PBR maps (Albedo, NormalDX, Roughness, Displacement, AO) for:
  - Slice 0: Dense Sand (Poly Haven: dense_sand) — compacted/wet shoreline sand
  - Slice 1: Ground 054 (ambientCG: Ground054)  — natural beach sand with organic relief
  - Slice 2: Ground 029 (ambientCG: Ground029)  — coarse sand with pebbles & shells
Compresses to 4096x4096 BC7 (13 mips) via texconv.exe and packs into data/materials/sand_4k.pak.
"""
import argparse
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import zipfile
import zlib
from pathlib import Path

import numpy as np
import requests
from PIL import Image

Image.MAX_IMAGE_PIXELS = None

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"
TEXCONV_URL = "https://github.com/microsoft/DirectXTex/releases/latest/download/texconv.exe"
RES_PX = 4096
MIPS = 13


def session() -> requests.Session:
    s = requests.Session()
    s.headers.update({"User-Agent": UA})
    return s


def download_file(sess: requests.Session, url: str, dest: Path) -> None:
    if dest.exists() and dest.stat().st_size > 1024:
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".part")
    with sess.get(url, stream=True, timeout=180) as r:
        r.raise_for_status()
        with open(tmp, "wb") as f:
            for chunk in r.iter_content(1024 * 1024):
                if chunk:
                    f.write(chunk)
    tmp.replace(dest)


def ensure_texconv(tool_dir: Path) -> Path:
    tc = tool_dir / "texconv.exe"
    if tc.exists() and tc.stat().st_size > 100000:
        return tc
    print("[texconv] Downloading Microsoft DirectXTex texconv.exe ...")
    download_file(session(), TEXCONV_URL, tc)
    return tc


def fetch_polyhaven_dense_sand(sess: requests.Session, cache: Path) -> dict:
    slug = "dense_sand"
    d = cache / slug
    d.mkdir(parents=True, exist_ok=True)
    j = sess.get(f"https://api.polyhaven.com/files/{slug}", timeout=30).json()
    want = {
        "diff": ("Diffuse", "jpg"),
        "norm": ("nor_dx", "png"),
        "rough": ("Rough", "jpg"),
        "disp": ("Displacement", "png"),
        "ao": ("AO", "jpg"),
    }
    out = {}
    for k, (api_k, ext_pref) in want.items():
        node = j.get(api_k, {}).get("4k", {})
        fmt = ext_pref if ext_pref in node else next(iter(node.keys()))
        url = node[fmt]["url"]
        p = d / f"{slug}_{k}_4k.{fmt}"
        print(f"  [PolyHaven] {slug} {api_k} 4K ({fmt}) ...")
        download_file(sess, url, p)
        out[k] = p
    return out


def fetch_ambientcg_set(sess: requests.Session, cache: Path, asset_id: str) -> dict:
    d = cache / asset_id
    d.mkdir(parents=True, exist_ok=True)
    zip_path = d / f"{asset_id}_4K-JPG.zip"
    if not zip_path.exists():
        j = sess.get(f"https://ambientcg.com/api/v2/full_json?id={asset_id}&include=downloadData", timeout=30).json()
        dls = j["foundAssets"][0]["downloadFolders"]["default"]["downloadFiletypeCategories"]["zip"]["downloads"]
        url = None
        for item in dls:
            if item.get("attribute") == "4K-JPG":
                url = item["downloadLink"]
                break
        if not url:
            raise RuntimeError(f"4K-JPG download not found for {asset_id}")
        print(f"  [ambientCG] Downloading {asset_id}_4K-JPG.zip ...")
        download_file(sess, url, zip_path)

    out = {}
    with zipfile.ZipFile(zip_path, "r") as zf:
        names = zf.namelist()
        def extract_match(suffix_keys):
            for sk in suffix_keys:
                for n in names:
                    nl = n.lower()
                    if sk in nl and (nl.endswith(".jpg") or nl.endswith(".png")):
                        dest = d / Path(n).name
                        if not dest.exists():
                            with zf.open(n) as src, open(dest, "wb") as dst:
                                shutil.copyfileobj(src, dst)
                        return dest
            return None

        out["diff"] = extract_match(["_color.", "_albedo."])
        out["norm"] = extract_match(["_normaldx.", "_normalgl."])
        out["rough"] = extract_match(["_roughness."])
        out["disp"] = extract_match(["_displacement.", "_height."])
        out["ao"] = extract_match(["_ambientocclusion.", "_ao."])
        if out["norm"] and "_normalgl." in out["norm"].name.lower():
            out["norm_gl"] = True
    for k in ("diff", "norm", "rough", "disp"):
        if not out.get(k):
            raise RuntimeError(f"Missing {k} map in {zip_path}: {names}")
    return out


def build_packed_pngs(paths: dict, out_dir: Path, name: str):
    p0 = out_dir / f"{name}_map0.png"
    p1 = out_dir / f"{name}_map1.png"
    m_json = out_dir / f"{name}_mean.json"
    if p0.exists() and p1.exists() and m_json.exists():
        return p0, p1, json.loads(m_json.read_text())

    print(f"  [Pack] Building 4096x4096 RGBA8 maps for {name} ...")
    diff = Image.open(paths["diff"]).convert("RGB").resize((RES_PX, RES_PX), Image.Resampling.LANCZOS)
    d_np = np.asarray(diff, dtype=np.uint8)
    lin = (d_np.astype(np.float32) / 255.0) ** 2.2
    mean_rgb = [float(lin[:, :, c].mean()) for c in range(3)]

    if paths.get("ao"):
        ao = Image.open(paths["ao"]).convert("L").resize((RES_PX, RES_PX), Image.Resampling.LANCZOS)
        ao_np = np.asarray(ao, dtype=np.uint8)
    else:
        ao_np = np.full((RES_PX, RES_PX), 255, dtype=np.uint8)

    map0 = np.dstack([d_np, ao_np])
    Image.fromarray(map0, "RGBA").save(p0, compress_level=1)

    norm = Image.open(paths["norm"]).convert("RGB").resize((RES_PX, RES_PX), Image.Resampling.LANCZOS)
    n_np = np.asarray(norm, dtype=np.uint8)
    if paths.get("norm_gl"):
        n_np[:, :, 1] = 255 - n_np[:, :, 1]

    rough = Image.open(paths["rough"]).convert("L").resize((RES_PX, RES_PX), Image.Resampling.LANCZOS)
    r_np = np.asarray(rough, dtype=np.uint8)
    mean_r = float(r_np.mean() / 255.0)

    disp = Image.open(paths["disp"]).convert("L").resize((RES_PX, RES_PX), Image.Resampling.LANCZOS)
    disp_np = np.asarray(disp, dtype=np.uint8)

    map1 = np.dstack([n_np[:, :, 0], n_np[:, :, 1], r_np, disp_np])
    Image.fromarray(map1, "RGBA").save(p1, compress_level=1)

    mean = mean_rgb + [mean_r]
    m_json.write_text(json.dumps(mean))
    return p0, p1, mean


def compress_bc7_texconv(texconv: Path, png_path: Path, srgb: bool, work_dir: Path) -> bytes:
    fmt = "BC7_UNORM_SRGB" if srgb else "BC7_UNORM"
    out_dds = work_dir / (png_path.stem + ".dds")
    if out_dds.exists():
        out_dds.unlink()
    cmd = [
        str(texconv),
        "-nologo", "-y",
        "-f", fmt,
        "-m", str(MIPS),
        "-bc", "q",
        "-o", str(work_dir),
        str(png_path),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0 or not out_dds.exists():
        raise RuntimeError(f"texconv failed for {png_path}: {res.stderr or res.stdout}")
    raw = out_dds.read_bytes()
    out_dds.unlink()
    if raw[:4] != b"DDS ":
        raise RuntimeError(f"Invalid DDS output for {png_path}")
    # Strip standard 128-byte DDS header (or 148 bytes if DX10 extended header)
    fourcc = raw[84:88]
    hdr_len = 148 if fourcc == b"DX10" else 128
    return raw[hdr_len:]


def main():
    ap = argparse.ArgumentParser(description="Build 4K BC7 photogrammetry sand pack (data/materials/sand_4k.pak)")
    ap.add_argument("--out", default=str(Path(__file__).resolve().parents[2] / "data" / "materials" / "sand_4k.pak"))
    ap.add_argument("--fetch-only", action="store_true", help="Download and pack RGBA PNGs without running texconv.exe")
    args = ap.parse_args()

    root = Path(__file__).resolve().parents[2]
    cache = root / "assets_src" / "sand_4k_cache"
    work = cache / "_work"
    work.mkdir(parents=True, exist_ok=True)
    sess = session()

    print("[1/3] Fetching 4K CC0 photogrammetry sand sets (Dense Sand, Ground054, Ground029)...")
    sets = [
        ("dense_sand", fetch_polyhaven_dense_sand(sess, cache)),
        ("Ground054", fetch_ambientcg_set(sess, cache, "Ground054")),
        ("Ground029", fetch_ambientcg_set(sess, cache, "Ground029")),
    ]

    packed = []
    means = []
    for name, paths in sets:
        p0, p1, mn = build_packed_pngs(paths, work, name)
        packed.append((name, p0, p1))
        means.append(mn)

    if args.fetch_only:
        print("[fetch-only] Downloaded and prepared all 4K RGBA maps successfully.")
        return

    texconv = ensure_texconv(Path(__file__).resolve().parent)
    print("[2/3] Compressing 3 x 4096x4096 BC7 (13 mips) sand slices via texconv.exe...")
    map0_blob = bytearray()
    map1_blob = bytearray()
    for name, p0, p1 in packed:
        c0 = work / f"{name}_map0.bc7"
        c1 = work / f"{name}_map1.bc7"
        if not c0.exists():
            print(f"  Compressing {name} Albedo+AO -> 4096px BC7...")
            c0.write_bytes(compress_bc7_texconv(texconv, p0, True, work))
        else:
            print(f"  [cached] {name} Albedo+AO")
        if not c1.exists():
            print(f"  Compressing {name} Normal+Rough+Disp -> 4096px BC7...")
            c1.write_bytes(compress_bc7_texconv(texconv, p1, False, work))
        else:
            print(f"  [cached] {name} Normal+Rough+Disp")
        map0_blob += c0.read_bytes()
        map1_blob += c1.read_bytes()

    print("[3/3] Writing AGSD sand_4k.pak...")
    z0 = zlib.compress(bytes(map0_blob), level=6)
    z1 = zlib.compress(bytes(map1_blob), level=6)
    out_p = Path(args.out)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    with open(out_p, "wb") as f:
        f.write(struct.pack("<4sIIIII", b"AGSD", 1, len(packed), RES_PX, RES_PX, MIPS))
        for mn in means:
            f.write(struct.pack("<4f", *mn))
        f.write(struct.pack("<QQ", len(z0), len(z1)))
        f.write(z0)
        f.write(z1)

    legacy = root / "data" / "sand_4k.pak"
    shutil.copy2(out_p, legacy)
    print(f"Done! Wrote {out_p} ({out_p.stat().st_size / (1024*1024):.1f} MB) and copied to {legacy}")


if __name__ == "__main__":
    main()
