#!/usr/bin/env python3
"""
SINK Engine — Poly Haven 4K CC0 PBR Texture Fetcher & BC7 Packer
Downloads genuine 4K CC0 PBR textures from Poly Haven (api.polyhaven.com),
compresses Ultra (4096x4096, 13 mips) to hardware BC7 via Microsoft texconv.exe,
keeps Low/Medium/High lightweight for integrated GPUs, and builds data/materials/textures.pak.
"""
import argparse
import concurrent.futures
import json
import os
import struct
import subprocess
import sys
import urllib.request
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

REPO = Path(__file__).resolve().parents[2]

UA = "Mozilla/5.0 (compatible; Google-Agent; +https://developers.google.com/crawling/docs/crawlers-fetchers/google-agent)"

MAT_ORDER = [
    "grass", "dry_grass", "dirt", "mud_soil", "gravel", "asphalt",
    "concrete", "rock", "cracked_earth", "forest_floor", "rubble", "paving",
    "brick", "plaster", "wood_planks", "corrugated_metal", "roof_tile", "floor_tile",
]

# 18 SINK materials x 4 unique Poly Haven CC0 4K PBR scans = 72 unique 4K texture sets
POLYHAVEN_MAP = {
    "grass":            ["aerial_grass_rock", "grass_path_2", "grass_path_3", "forrest_ground_01"],
    "dry_grass":        ["dry_ground_01", "dry_ground_rocks", "dry_riverbed_rock", "dry_mud_field_001"],
    "dirt":             ["dirt_floor", "brown_mud_02", "brown_mud_03", "sand_01"],
    "mud_soil":         ["brown_mud_leaves_01", "brown_mud", "brown_mud_dry", "mud_cracked_dry_03"],
    "gravel":           ["gravel_road", "gravel_concrete_03", "pebble_embedded_concrete", "gravelly_sand"],
    "asphalt":          ["asphalt_01", "asphalt_02", "asphalt_03", "aerial_asphalt_01"],
    "concrete":         ["concrete_floor_worn_001", "concrete_floor_02", "concrete_wall_001", "concrete_layers"],
    "rock":             ["rock_face_03", "aerial_rocks_02", "aerial_rocks_04", "rock_boulder_dry"],
    "cracked_earth":    ["cracked_red_ground", "mud_cracked_dry_riverbed_002", "dry_riverbed_rock", "sandstone_cracks"],
    "forest_floor":     ["forest_ground_04", "forest_leaves_02", "forest_leaves_04", "leaves_forest_ground"],
    "rubble":           ["rubble", "broken_brick_wall", "rocks_ground_02", "gravel_stones"],
    "paving":           ["cobblestone_floor_04", "cobblestone_pavement", "large_square_pattern_01", "hexagonal_concrete_paving"],
    "brick":            ["red_brick", "red_brick_03", "brick_4", "cracked_concrete_wall"],
    "plaster":          ["painted_plaster_wall", "white_plaster_02", "beige_wall_001", "plaster_grey_04"],
    "wood_planks":      ["weathered_brown_planks", "brown_planks_03", "wood_floor", "plank_flooring_04"],
    "corrugated_metal": ["corrugated_iron", "corrugated_iron_02", "metal_plate", "rusty_metal_02"],
    "roof_tile":        ["roof_09", "clay_roof_tiles", "ceramic_roof_01", "roof_slates_02"],
    "floor_tile":       ["stone_tiles_02", "laminate_floor_02", "marble_01", "anti_skid_tiles"],
}


# Exact 256-entry SINK voxel palette -> (matIdx, tintMode, flags)
PALETTE_MAP = [
    (-1,0,0),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),
    (6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),(6,1,1),
    (6,1,1),(12,1,1),(12,1,1),(12,1,1),(12,1,1),(12,1,1),(12,1,1),(12,1,1),
    (12,1,1),(12,1,1),(12,1,1),(12,1,1),(12,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),
    (13,1,1),(13,1,1),(13,1,1),(13,1,1),(13,1,1),(7,0,1),(7,0,1),(7,0,1),
    (7,0,1),(11,1,1),(11,1,1),(11,1,1),(11,1,1),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),
    (15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),(15,1,1),
    (15,1,1),(15,1,1),(14,1,1),(14,1,1),(14,1,1),(14,1,1),(14,1,1),(14,1,1),
    (14,1,1),(14,1,1),(14,1,1),(14,1,1),(16,1,1),(16,1,1),(16,1,1),(16,1,1),
    (16,1,1),(16,1,1),(16,1,1),(16,1,1),(5,1,1),(5,1,1),(4,0,1),(4,0,1),
    (5,1,1),(-1,0,0),(-1,0,0),(17,1,1),(17,1,1),(17,1,1),(17,1,1),(-1,0,0),
    (2,0,1),(2,0,1),(0,0,1),(0,0,1),(0,0,1),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(12,1,1),(12,1,1),(12,1,1),(6,1,1),
    (6,1,1),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
    (-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),(-1,0,0),
]


def load_detail_raws(out_path: Path):
    for det_dir in [
        REPO / "assets_src" / "textures" / "textures" / "detail",
        REPO / "ArchGame" / "assets_src" / "textures" / "textures" / "detail",
    ]:
        if (det_dir / "detail_albedo.png").exists():
            detail_specs = [("detail_albedo.png", 1), ("detail_normal.png", 0), ("detail_mottle.png", 0)]
            detail_raws = []
            for fn, is_srgb in detail_specs:
                im = Image.open(det_dir / fn).convert("RGBA")
                mips = int(np.log2(im.width)) + 1
                detail_raws.append((im.width, mips, is_srgb, mip_chain_rgba8(im, im.width, mips)))
            return detail_raws

    # Fallback: extract existing detail blobs directly from textures.pak (or .bak)
    for cand in [
        out_path.with_suffix(".pak.bak"),
        out_path,
        REPO / "data" / "materials" / "textures.pak",
        REPO / "data" / "textures.pak",
    ]:
        if cand.exists():
            data = cand.read_bytes()
            if data[:4] == b"AGTX":
                det_off = 24 + 18 * 40 + 256 * 4 + 4 * 32
                detail_raws = []
                for i in range(3):
                    px, mips, is_srgb, off, csz, usz, crc = struct.unpack_from("<IIIIIII", data, det_off + i * 28)
                    raw = zlib.decompress(data[off:off + csz])
                    detail_raws.append((px, mips, is_srgb, raw))
                return detail_raws

    # Ultimate fallback: neutral 128px detail maps
    neutral = Image.new("RGBA", (128, 128), (128, 128, 128, 255))
    nraw = mip_chain_rgba8(neutral, 128, 8)
    return [(128, 8, 1, nraw), (128, 8, 0, nraw), (128, 8, 0, nraw)]

TEXCONV_URL = "https://github.com/microsoft/DirectXTex/releases/latest/download/texconv.exe"


def http_get_json(url: str) -> dict:
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=25) as r:
        return json.loads(r.read().decode("utf-8"))


def download_file(url: str, dst: Path):
    if dst.exists() and dst.stat().st_size > 1024:
        return
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    for attempt in range(5):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": UA})
            with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
                while True:
                    chunk = r.read(1024 * 256)
                    if not chunk:
                        break
                    f.write(chunk)
            tmp.replace(dst)
            return
        except Exception as e:
            if attempt == 4:
                raise
            print(f"  [retry {attempt + 1}/5] {dst.name}: {e}")


def ensure_texconv(tool_dir: Path) -> Path:
    tc = tool_dir / "texconv.exe"
    if not tc.exists():
        print(f"[texconv] Downloading official Microsoft DirectXTex texconv.exe ...")
        download_file(TEXCONV_URL, tc)
    return tc


def read_dds_payload(dds_path: Path) -> bytes:
    """Extracts raw mipmap payload bytes from a DDS (DX10 BC7) file."""
    data = dds_path.read_bytes()
    if data[:4] != b"DDS ":
        raise RuntimeError(f"Invalid DDS header: {dds_path}")
    # DDS_HEADER is 124 bytes after 4-byte magic; check pixelFormat FourCC at offset 84
    fourcc = data[84:88]
    offset = 128
    if fourcc == b"DX10":
        offset += 20  # DDS_HEADER_DXT10
    return data[offset:]


def srgb_to_linear(u8: np.ndarray) -> np.ndarray:
    x = u8.astype(np.float32) / 255.0
    return np.where(x <= 0.04045, x / 12.92, np.power((x + 0.055) / 1.055, 2.4))


def mip_chain_rgba8(img_rgba: Image.Image, target_px: int, mip_count: int) -> bytes:
    im = img_rgba.resize((target_px, target_px), Image.Resampling.LANCZOS)
    chunks = []
    cur = im
    s = target_px
    for m in range(mip_count):
        if m > 0:
            s = max(1, s // 2)
            cur = cur.resize((s, s), Image.Resampling.LANCZOS)
        chunks.append(cur.tobytes("raw", "RGBA"))
    return b"".join(chunks)


def fetch_slug_maps(slug: str, cache_dir: Path, res: str = "4k") -> dict:
    sdir = cache_dir / slug
    sdir.mkdir(parents=True, exist_ok=True)
    meta_file = sdir / "files.json"
    if meta_file.exists():
        files = json.loads(meta_file.read_text(encoding="utf-8"))
    else:
        files = http_get_json(f"https://api.polyhaven.com/files/{slug}")
        meta_file.write_text(json.dumps(files), encoding="utf-8")

    want = {
        "diff": ("Diffuse", ["jpg", "png"]),
        "nor":  ("nor_dx",  ["png", "jpg"]),
        "rough":("Rough",   ["jpg", "png"]),
        "ao":   ("AO",      ["jpg", "png"]),
        "disp": ("Displacement", ["jpg", "png"]),
    }
    paths = {}
    for key, (ph_key, fmts) in want.items():
        if ph_key not in files:
            continue
        res_dict = files[ph_key].get(res) or files[ph_key].get("2k") or files[ph_key].get("1k")
        if not res_dict:
            continue
        for fmt in fmts:
            if fmt in res_dict:
                url = res_dict[fmt]["url"]
                ext = ".png" if fmt == "png" else ".jpg"
                out_p = sdir / f"{slug}_{key}_{res}{ext}"
                download_file(url, out_p)
                paths[key] = out_p
                break
    return paths


def build_slice_images(paths: dict, size_px: int):
    diff = Image.open(paths["diff"]).convert("RGB").resize((size_px, size_px), Image.Resampling.LANCZOS)
    if "rough" in paths:
        rough = Image.open(paths["rough"]).convert("L").resize((size_px, size_px), Image.Resampling.LANCZOS)
    else:
        rough = Image.new("L", (size_px, size_px), 204)

    r, g, b = diff.split()
    map0 = Image.merge("RGBA", (r, g, b, rough))

    if "nor" in paths:
        nor = Image.open(paths["nor"]).convert("RGB").resize((size_px, size_px), Image.Resampling.LANCZOS)
        nr, ng, _ = nor.split()
    else:
        nr = Image.new("L", (size_px, size_px), 128)
        ng = Image.new("L", (size_px, size_px), 128)

    ao = Image.open(paths["ao"]).convert("L").resize((size_px, size_px), Image.Resampling.LANCZOS) if "ao" in paths else Image.new("L", (size_px, size_px), 255)
    disp = Image.open(paths["disp"]).convert("L").resize((size_px, size_px), Image.Resampling.LANCZOS) if "disp" in paths else Image.new("L", (size_px, size_px), 128)
    map1 = Image.merge("RGBA", (nr, ng, ao, disp))
    return map0, map1


def compress_bc7_texconv(texconv: Path, png_path: Path, srgb: bool, work_dir: Path) -> bytes:
    fmt = "BC7_UNORM_SRGB" if srgb else "BC7_UNORM"
    cmd = [
        str(texconv),
        "-f", fmt,
        "-m", "0",          # full mipmap chain (13 mips for 4096)
        "-sepalpha",
        "-y",
        "-nologo",
        "-o", str(work_dir),
        str(png_path),
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"texconv failed for {png_path}: {res.stderr or res.stdout}")
    dds_path = work_dir / (png_path.stem + ".dds")
    payload = read_dds_payload(dds_path)
    dds_path.unlink(missing_ok=True)
    return payload


def main():
    ap = argparse.ArgumentParser(description="Fetch Poly Haven 4K CC0 PBR textures and pack AGTX BC7 textures.pak")
    ap.add_argument("--res", default="4k", choices=["1k", "2k", "4k"], help="Poly Haven resolution (default 4k)")
    ap.add_argument("--out", default=str(REPO / "data" / "materials" / "textures.pak"))
    ap.add_argument("--cache", default=str(REPO / "assets_src" / "polyhaven_cache"))
    ap.add_argument("--workers", type=int, default=6)
    args = ap.parse_args()

    res_px = {"1k": 1024, "2k": 2048, "4k": 4096}[args.res]
    ultra_mips = int(np.log2(res_px)) + 1

    cache_dir = Path(args.cache)
    work_dir = cache_dir / "_bc7_tmp"
    bc7_cache = cache_dir / f"_bc7_cache_{res_px}"
    work_dir.mkdir(parents=True, exist_ok=True)
    bc7_cache.mkdir(parents=True, exist_ok=True)
    texconv = ensure_texconv(Path(__file__).resolve().parent)

    # 1. Deduplicate slugs and download in parallel
    all_slugs = sorted({sl for slugs in POLYHAVEN_MAP.values() for sl in slugs})
    print(f"[1/4] Fetching {len(all_slugs)} unique Poly Haven {args.res.upper()} CC0 PBR sets...")
    slug_paths = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as ex:
        futs = {ex.submit(fetch_slug_maps, sl, cache_dir, args.res): sl for sl in all_slugs}
        done = 0
        for fut in concurrent.futures.as_completed(futs):
            sl = futs[fut]
            slug_paths[sl] = fut.result()
            done += 1
            print(f"  [{done:2d}/{len(all_slugs)}] {sl}")

    # 2. Build 72 slices (Low 16px, Med 32px, High 64px RGBA8 + Ultra 4096px BC7!)
    print(f"[2/4] Compressing 72 slices to {res_px}x{res_px} BC7 ({ultra_mips} mips)...")
    low_m0, med_m0, high_m0, high_m1 = [], [], [], []
    ultra_m0_files, ultra_m1_files = [], []
    mat_infos = []

    for mi, mat_name in enumerate(MAT_ORDER):
        slugs = POLYHAVEN_MAP[mat_name]
        mean_acc = np.zeros(3, dtype=np.float64)
        for vi, sl in enumerate(slugs):
            c_m0 = bc7_cache / f"{sl}_u0.bc7"
            c_m1 = bc7_cache / f"{sl}_u1.bc7"
            c_lm = bc7_cache / f"{sl}_small.bin"
            c_mn = bc7_cache / f"{sl}_mean.json"
            if c_m0.exists() and c_m1.exists() and c_lm.exists() and c_mn.exists():
                mean_acc += np.array(json.loads(c_mn.read_text(encoding="utf-8")), dtype=np.float64)
                sm = c_lm.read_bytes()
                s_low = len(mip_chain_rgba8(Image.new("RGBA", (16, 16)), 16, 5))
                s_med = len(mip_chain_rgba8(Image.new("RGBA", (32, 32)), 32, 6))
                s_hi  = len(mip_chain_rgba8(Image.new("RGBA", (64, 64)), 64, 7))
                low_m0.append(sm[:s_low])
                med_m0.append(sm[s_low:s_low + s_med])
                high_m0.append(sm[s_low + s_med:s_low + s_med + s_hi])
                high_m1.append(sm[s_low + s_med + s_hi:])
                ultra_m0_files.append(c_m0)
                ultra_m1_files.append(c_m1)
                print(f"  [cached] {mat_name}[{vi}] ({sl}) -> {res_px}px BC7")
                continue

            m0, m1 = build_slice_images(slug_paths[sl], res_px)
            arr0 = np.asarray(m0, dtype=np.uint8)
            sl_mean = srgb_to_linear(arr0[:, :, :3]).mean(axis=(0, 1))
            mean_acc += sl_mean

            b_low = mip_chain_rgba8(m0, 16, 5)
            b_med = mip_chain_rgba8(m0, 32, 6)
            b_h0  = mip_chain_rgba8(m0, 64, 7)
            b_h1  = mip_chain_rgba8(m1, 64, 7)
            low_m0.append(b_low)
            med_m0.append(b_med)
            high_m0.append(b_h0)
            high_m1.append(b_h1)

            p0 = work_dir / f"s_{mi}_{vi}_m0.png"
            p1 = work_dir / f"s_{mi}_{vi}_m1.png"
            m0.save(p0)
            m1.save(p1)
            u0 = compress_bc7_texconv(texconv, p0, True, work_dir)
            u1 = compress_bc7_texconv(texconv, p1, False, work_dir)
            p0.unlink(missing_ok=True)
            p1.unlink(missing_ok=True)

            c_m0.write_bytes(u0)
            c_m1.write_bytes(u1)
            c_lm.write_bytes(b_low + b_med + b_h0 + b_h1)
            c_mn.write_text(json.dumps(sl_mean.tolist()), encoding="utf-8")
            ultra_m0_files.append(c_m0)
            ultra_m1_files.append(c_m1)
            print(f"  Encoded {mat_name}[{vi}] ({sl}) -> {res_px}px BC7")

        mean_acc /= len(slugs)
        name_b = mat_name.encode("ascii")[:15].ljust(16, b"\x00")
        cat = 0 if mat_name in ("grass", "dry_grass", "dirt", "mud_soil", "gravel", "asphalt", "rock", "cracked_earth", "forest_floor", "rubble", "paving") else 1
        mat_infos.append(struct.pack("<16sfffffBBH", name_b, float(mean_acc[0]), float(mean_acc[1]), float(mean_acc[2]), 0.80, 2.0, 1, cat, 0))

    # 3. Palette map (exact 138/256 SINK palette mapping)
    pal_entries = [struct.pack("<hBB", m, t, fl) for (m, t, fl) in PALETTE_MAP]

    # 4. Pack detail maps + stream-compress tiers into AGTX v1 (low RAM, zero MemoryError)
    print("[3/4] Streaming compressed tiers to AGTX textures.pak...")
    out_path = Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    if out_path.exists() and not out_path.with_suffix(".pak.bak").exists():
        out_path.with_suffix(".pak.bak").write_bytes(out_path.read_bytes())
    detail_raws = load_detail_raws(out_path)

    def stream_compress_files(file_list, tmp_z_path: Path):
        co = zlib.compressobj(level=6)
        crc = 0
        raw_len = 0
        comp_len = 0
        with open(tmp_z_path, "wb") as zf:
            for fp in file_list:
                with open(fp, "rb") as rf:
                    while True:
                        chunk = rf.read(8 * 1024 * 1024)
                        if not chunk:
                            break
                        raw_len += len(chunk)
                        crc = zlib.crc32(chunk, crc)
                        c = co.compress(chunk)
                        if c:
                            zf.write(c)
                            comp_len += len(c)
            tail = co.flush()
            if tail:
                zf.write(tail)
                comp_len += len(tail)
        return comp_len, raw_len, (crc & 0xFFFFFFFF)

    tier_specs = [
        (16, 5, 0, b"".join(low_m0), None),
        (32, 6, 0, b"".join(med_m0), None),
        (64, 7, 1, b"".join(high_m0) + b"".join(high_m1), None),
        (res_px, ultra_mips, 3, None, ultra_m0_files + ultra_m1_files),
    ]
    del low_m0, med_m0, high_m0, high_m1

    header_size = 24
    table_size = 18 * 40 + 256 * 4 + 4 * 32 + 3 * 28
    cur_off = header_size + table_size

    tier_tocs = []
    tier_blobs = []
    ultra_z_path = work_dir / "_tier3_ultra.z"
    for ti, (px, mips, nrm_flags, raw, file_list) in enumerate(tier_specs):
        if file_list is not None:
            comp_len, raw_len, crc = stream_compress_files(file_list, ultra_z_path)
            tier_tocs.append(struct.pack("<IIIIIIII", px, mips, 72, nrm_flags, cur_off, comp_len, raw_len, crc))
            tier_blobs.append(("file", ultra_z_path))
            cur_off += comp_len
        else:
            comp = zlib.compress(raw, level=6)
            crc = zlib.crc32(raw) & 0xFFFFFFFF
            tier_tocs.append(struct.pack("<IIIIIIII", px, mips, 72, nrm_flags, cur_off, len(comp), len(raw), crc))
            tier_blobs.append(("bytes", comp))
            cur_off += len(comp)

    det_tocs = []
    det_comps = []
    for px, mips, is_srgb, raw in detail_raws:
        comp = zlib.compress(raw, level=6)
        crc = zlib.crc32(raw) & 0xFFFFFFFF
        det_tocs.append(struct.pack("<IIIIIII", px, mips, is_srgb, cur_off, len(comp), len(raw), crc))
        det_comps.append(comp)
        cur_off += len(comp)

    table_bytes = b"".join(mat_infos) + b"".join(pal_entries) + b"".join(tier_tocs) + b"".join(det_tocs)
    table_crc = zlib.crc32(table_bytes) & 0xFFFFFFFF
    hdr = struct.pack("<4sIIIII", b"AGTX", 1, 18, 4, 3, table_crc)

    with open(out_path, "wb") as f:
        f.write(hdr)
        f.write(table_bytes)
        for kind, payload in tier_blobs:
            if kind == "bytes":
                f.write(payload)
            else:
                with open(payload, "rb") as zf:
                    while True:
                        buf = zf.read(8 * 1024 * 1024)
                        if not buf:
                            break
                        f.write(buf)
                payload.unlink(missing_ok=True)
        for c in det_comps:
            f.write(c)

    print(f"[4/4] Done! Wrote {out_path} ({out_path.stat().st_size / (1024*1024):.1f} MB)")


if __name__ == "__main__":
    main()
