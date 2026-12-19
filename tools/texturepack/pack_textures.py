#!/usr/bin/env python3
"""Build data/textures.pak from assets_src/textures/ and tools/citygen/materials.py.

Binary format (little-endian):
  Header:
    char[4]   magic = "AGTX"
    uint32    version = 1
    uint32    matCount (= 18)
    uint32    tierCount (= 4: low, medium, high, ultra)
    uint32    detailCount (= 3: detail_albedo, detail_normal, detail_mottle)
    uint32    tableCrc32   (CRC32 of MatInfo[18] + PalMap[256] + TierToc[4] + DetailToc[3])

  MatInfo[18] (32 bytes each):
    char[16]  name (null-padded)
    float32   meanLinR, meanLinG, meanLinB
    float32   roughBase, normalStrength
    uint8     tintMode (0 = replace, 1 = multiply_normalized)
    uint8     category (0 = ground, 1 = surface)
    uint16    pad

  PalMap[256] (4 bytes each):
    int16     matIdx (-1 = untextured, else 0..17)
    uint8     tintMode (0 = replace, 1 = multiply_normalized)
    uint8     flags (bit0 = valid)

  TierToc[4] (32 bytes each):
    uint32    tilePx        (16, 32, 64, 128)
    uint32    mipCount      (5, 6, 7, 8)
    uint32    sliceCount    (72 = 18 * 4)
    uint32    hasNormalMap  (0 for low/medium, 1 for high/ultra)
    uint32    dataOffset    (byte offset in pak)
    uint32    compressedSize
    uint32    uncompressedSize
    uint32    crc32         (CRC32 of uncompressed payload)

  DetailToc[3] (24 bytes each):
    uint32    sizePx        (512)
    uint32    mipCount      (10)
    uint32    isSrgb        (1 for detail_albedo, 0 for normal/mottle)
    uint32    dataOffset
    uint32    compressedSize
    uint32    uncompressedSize
    uint32    crc32

  Payloads:
    Each tier payload (uncompressed) is:
      map0 (albedo.rgb sRGB + rough.a linear): for each slice 0..71, for each mip 0..mipCount-1: w*h*4 RGBA8
      map1 (if hasNormalMap, normal.xy DX + ao.b + height.a): same slice/mip layout
    Each detail payload (uncompressed) is:
      for each mip 0..mipCount-1: w*h*4 RGBA8
"""

import fnmatch
import json
import math
import os
import struct
import sys
import zlib
from pathlib import Path

import numpy as np
from PIL import Image

REPO = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools" / "citygen"))
import materials as city_mats  # noqa: E402

MAT_ORDER = [
    "grass", "dry_grass", "dirt", "mud_soil", "gravel", "asphalt",
    "concrete", "rock", "cracked_earth", "forest_floor", "rubble", "paving",
    "brick", "plaster", "wood_planks", "corrugated_metal", "roof_tile", "floor_tile",
]
TIERS = [
    ("low", 16, False),
    ("medium", 32, False),
    ("high", 64, True),
    ("ultra", 128, True),
]
DETAILS = [
    ("detail_albedo.png", 1, False),
    ("detail_normal.png", 0, True),
    ("detail_mottle.png", 0, False),
]


def srgb_to_linear(u8: np.ndarray) -> np.ndarray:
    x = u8.astype(np.float32) / 255.0
    return np.where(x <= 0.04045, x / 12.92, np.power((x + 0.055) / 1.055, 2.4))


def linear_to_srgb_u8(lin: np.ndarray) -> np.ndarray:
    x = np.clip(lin, 0.0, 1.0)
    s = np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)
    return np.clip(np.round(s * 255.0), 0, 255).astype(np.uint8)


def mip_count_for(size: int) -> int:
    c = 1
    while size > 1:
        size >>= 1
        c += 1
    return c


def gen_mips_rgba(img: np.ndarray, rgb_srgb: bool, xy_normal: bool) -> list[np.ndarray]:
    """Generate full mip chain from HxWx4 uint8 array down to 1x1."""
    mips = [img]
    cur = img
    while cur.shape[0] > 1 or cur.shape[1] > 1:
        h, w, _ = cur.shape
        nh, nw = max(1, h // 2), max(1, w // 2)
        if h == 1:
            b = cur.reshape(1, nw, 2, 4)
        elif w == 1:
            b = cur.reshape(nh, 2, 1, 4)
        else:
            b = cur.reshape(nh, 2, nw, 2, 4).transpose(0, 2, 1, 3, 4).reshape(nh, nw, 4, 4)
        out = np.empty((nh, nw, 4), dtype=np.uint8)
        if rgb_srgb:
            lin = srgb_to_linear(b[..., :3]).mean(axis=-2)
            out[..., :3] = linear_to_srgb_u8(lin)
            out[..., 3] = np.clip(np.round(b[..., 3].astype(np.float32).mean(axis=-1)), 0, 255).astype(np.uint8)
        elif xy_normal:
            nx = (b[..., 0].astype(np.float32) / 127.5 - 1.0).mean(axis=-1)
            ny = (b[..., 1].astype(np.float32) / 127.5 - 1.0).mean(axis=-1)
            nz = np.sqrt(np.maximum(0.0, 1.0 - np.clip(nx * nx + ny * ny, 0.0, 0.999)))
            l = np.sqrt(nx * nx + ny * ny + nz * nz) + 1e-6
            nx /= l
            ny /= l
            out[..., 0] = np.clip(np.round((nx * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
            out[..., 1] = np.clip(np.round((ny * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
            out[..., 2] = np.clip(np.round(b[..., 2].astype(np.float32).mean(axis=-1)), 0, 255).astype(np.uint8)
            out[..., 3] = np.clip(np.round(b[..., 3].astype(np.float32).mean(axis=-1)), 0, 255).astype(np.uint8)
        else:
            out = np.clip(np.round(b.astype(np.float32).mean(axis=-2)), 0, 255).astype(np.uint8)
        mips.append(out)
        cur = out
    return mips


def load_rgb(path: Path, expected_px: int) -> np.ndarray:
    im = Image.open(path).convert("RGB")
    if im.size != (expected_px, expected_px):
        raise ValueError(f"{path}: expected {expected_px}x{expected_px}, got {im.size}")
    return np.asarray(im, dtype=np.uint8)


def load_gray(path: Path, expected_px: int) -> np.ndarray:
    im = Image.open(path).convert("L")
    if im.size != (expected_px, expected_px):
        raise ValueError(f"{path}: expected {expected_px}x{expected_px}, got {im.size}")
    return np.asarray(im, dtype=np.uint8)


def split_2x2(sheet: np.ndarray, tile_px: int) -> list[np.ndarray]:
    # Row-major: v0 (0,0), v1 (0,1), v2 (1,0), v3 (1,1)
    return [
        sheet[0:tile_px, 0:tile_px],
        sheet[0:tile_px, tile_px:2 * tile_px],
        sheet[tile_px:2 * tile_px, 0:tile_px],
        sheet[tile_px:2 * tile_px, tile_px:2 * tile_px],
    ]


def build_palette_mapping(manifest: dict) -> tuple[list[tuple[int, int]], list[str]]:
    """Map each palette entry 0..255 to (matIdx, tintMode) or (-1, 0)."""
    mat_id_to_name = {m[0]: m[1] for m in city_mats.MATERIALS}
    mats_json = manifest["materials"]
    mat_name_to_idx = {n: i for i, n in enumerate(MAT_ORDER)}

    # Explicit exclusions: glass, emissive, translucent, water, vehicle paints, furniture/props
    EXCLUDED_GAME_MATS = {
        "air", "glass", "light", "water_decor", "rubber_plastic", "fabric",
        "steel", "crude_oil", "pipe_steel", "flammable_fuel",
        "steel_tube", "foam_cushion", "leather", "plastic_casing",
        "paper_books", "cardboard", "textile_thin", "plastic_thin",
    }
    EXCLUDED_PREFIXES = (
        "paint_", "glass_", "light_", "neon_", "screen_", "water_",
        "foliage_", "bark_", "palm_trunk_", "asphalt_marking_", "marking_",
        "fp_", "lam_", "cer_",
    )

    mapping: list[tuple[int, int]] = [(-1, 0)] * 256
    report_lines: list[str] = []
    mapped_cnt = 0

    for idx, entry in enumerate(city_mats.PALETTE):
        pname, gmat_id, rgb, emissive, rough_u8, flags = entry
        gmat_name = mat_id_to_name.get(gmat_id, "unknown")

        # Keep translucent, emissive, water, props/vehicles/furniture untextured
        if idx == 0 or emissive > 0 or (flags & (city_mats.FLAG_TRANSLUCENT | city_mats.FLAG_NIGHT_LIGHT | city_mats.FLAG_ALWAYS_EMISSIVE | city_mats.FLAG_WATER)):
            report_lines.append(f"  [{idx:3d}] {pname:24s} ({gmat_name:19s}) -> UNTEXTURED (flag/emissive/air)")
            continue
        if gmat_name in EXCLUDED_GAME_MATS or any(pname.startswith(p) for p in EXCLUDED_PREFIXES):
            report_lines.append(f"  [{idx:3d}] {pname:24s} ({gmat_name:19s}) -> UNTEXTURED (excluded category)")
            continue

        chosen = None
        reason = ""
        # 1. Exact/glob palette_hints match
        for mname in MAT_ORDER:
            for hint in mats_json[mname].get("palette_hints", []):
                if ":" in hint or "/" in hint or " " in hint:
                    continue
                if fnmatch.fnmatch(pname, hint):
                    chosen = mname
                    reason = f"hint:{hint}"
                    break
            if chosen:
                break

        # 2. Fallback to game_materials match (prefer specific building surfaces)
        if not chosen:
            if pname.startswith("bunker_concrete") or pname.startswith("foundation"):
                chosen = "concrete"
                reason = "rule:concrete"
            elif pname.startswith("granite_dark"):
                chosen = "paving"
                reason = "rule:granite->paving"
            elif pname.startswith("sheet_") or pname.startswith("container_"):
                chosen = "corrugated_metal"
                reason = "rule:metal_sheet"
            else:
                for mname in MAT_ORDER:
                    if gmat_name in mats_json[mname].get("game_materials", []):
                        chosen = mname
                        reason = f"game_mat:{gmat_name}"
                        break

        if chosen:
            mi = mat_name_to_idx[chosen]
            tmode = 0 if mats_json[chosen]["tint_mode"] == "replace" else 1
            mapping[idx] = (mi, tmode)
            mapped_cnt += 1
            tstr = "replace" if tmode == 0 else "multiply_norm"
            report_lines.append(f"  [{idx:3d}] {pname:24s} ({gmat_name:19s}) -> {chosen:17s} [{tstr:13s}] ({reason})")
        else:
            report_lines.append(f"  [{idx:3d}] {pname:24s} ({gmat_name:19s}) -> UNTEXTURED (no match)")

    summary = f"Palette coverage: {mapped_cnt}/{len(city_mats.PALETTE)} entries mapped to 18 texture materials."
    return mapping, [summary] + report_lines


def main() -> int:
    src_root = REPO / "assets_src" / "textures"
    out_pak = REPO / "data" / "textures.pak"
    out_rep = REPO / "data" / "textures_report.txt"
    out_pak.parent.mkdir(parents=True, exist_ok=True)

    manifest_path = src_root / "textures_manifest.json"
    if not manifest_path.exists():
        print(f"ERROR: missing {manifest_path}", file=sys.stderr)
        return 1
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

    # Validate 18 materials
    mats_json = manifest["materials"]
    if len(mats_json) != 18 or set(mats_json.keys()) != set(MAT_ORDER):
        print(f"ERROR: expected 18 materials {MAT_ORDER}, got {list(mats_json.keys())}", file=sys.stderr)
        return 1

    # Build MatInfo[18]
    mat_infos = bytearray()
    for mname in MAT_ORDER:
        m = mats_json[mname]
        srgb = np.array(m["mean_albedo_srgb"], dtype=np.uint8)
        lin = srgb_to_linear(srgb)
        tint = 0 if m["tint_mode"] == "replace" else 1
        cat = 0 if m["category"] == "ground" else 1
        nb = mname.encode("ascii")[:15].ljust(16, b"\x00")
        mat_infos += struct.pack(
            "<16s5fBBH", nb, float(lin[0]), float(lin[1]), float(lin[2]),
            float(m["roughness_base"]), float(m["normal_strength"]), tint, cat, 0
        )

    # Build PalMap[256]
    pal_map, cov_lines = build_palette_mapping(manifest)
    pal_bytes = bytearray()
    for mi, tmode in pal_map:
        pal_bytes += struct.pack("<hBB", mi, tmode, 1 if mi >= 0 else 0)

    # Build tier payloads
    tier_blobs: list[tuple[int, int, int, int, bytes, int, int]] = []
    report = [
        "ArchGame / SINK Texture Pack Build Report",
        "=========================================",
        "Format choice: Uncompressed RGBA8 on GPU (R8G8B8A8_UNORM_SRGB for albedo+rough,",
        "  R8G8B8A8_UNORM for normal+ao+height) with zlib compression inside data/textures.pak.",
        "  Justification: Total GPU memory is tiny (~0.10 MB Low, ~0.39 MB Med, ~3.15 MB High,",
        "  ~16.6 MB Ultra incl. 512px detail maps), works on 100% of D3D11 GPUs/WARP, and avoids",
        "  4x4 BC7 block artifacts on crisp 16x16 / 32x32 pixel-art tiles.",
        "",
        "Tier Memory & Size Summary:",
    ]

    for tname, tile_px, has_norm in TIERS:
        sheet_px = tile_px * 2
        mips = mip_count_for(tile_px)
        map0_buf = bytearray()
        map1_buf = bytearray()

        for mname in MAT_ORDER:
            files = mats_json[mname]["files"][tname]
            alb_sheet = load_rgb(src_root / files["albedo"], sheet_px)
            if "rough" in files:
                rgh_sheet = load_gray(src_root / files["rough"], sheet_px)
            else:
                rval = int(round(mats_json[mname]["roughness_base"] * 255.0))
                rgh_sheet = np.full((sheet_px, sheet_px), rval, dtype=np.uint8)

            alb_tiles = split_2x2(alb_sheet, tile_px)
            rgh_tiles = split_2x2(rgh_sheet, tile_px)
            for v in range(4):
                rgba = np.dstack([alb_tiles[v], rgh_tiles[v]])
                for mip in gen_mips_rgba(rgba, rgb_srgb=True, xy_normal=False):
                    map0_buf += mip.tobytes()

            if has_norm:
                nrm_sheet = load_rgb(src_root / files["normal"], sheet_px)
                ao_sheet = load_gray(src_root / files["ao"], sheet_px)
                if "height" in files:
                    hgt_sheet = load_gray(src_root / files["height"], sheet_px)
                else:
                    hgt_sheet = np.full((sheet_px, sheet_px), 128, dtype=np.uint8)

                nrm_tiles = split_2x2(nrm_sheet, tile_px)
                ao_tiles = split_2x2(ao_sheet, tile_px)
                hgt_tiles = split_2x2(hgt_sheet, tile_px)
                for v in range(4):
                    # Flip OpenGL G -> DirectX G (255 - G)
                    nx = nrm_tiles[v][..., 0]
                    ny = (255 - nrm_tiles[v][..., 1]).astype(np.uint8)
                    rgba1 = np.dstack([nx, ny, ao_tiles[v], hgt_tiles[v]])
                    for mip in gen_mips_rgba(rgba1, rgb_srgb=False, xy_normal=True):
                        map1_buf += mip.tobytes()

        raw = bytes(map0_buf) + bytes(map1_buf)
        crc = zlib.crc32(raw) & 0xFFFFFFFF
        comp = zlib.compress(raw, level=6)
        tier_blobs.append((tile_px, mips, 72, 1 if has_norm else 0, comp, len(raw), crc))
        report.append(
            f"  {tname:7s}: tile={tile_px:3d}px, mips={mips}, maps={'albedo+norm' if has_norm else 'albedo     '}, "
            f"GPU={len(raw)/1048576.0:6.2f} MB, pak={len(comp)/1048576.0:5.2f} MB, crc=0x{crc:08x}"
        )

    # Build detail payloads (Ultra close-up 512x512)
    detail_blobs: list[tuple[int, int, int, bytes, int, int]] = []
    detail_gpu_total = 0
    for fname, is_srgb, is_norm in DETAILS:
        p = src_root / "textures" / "detail" / fname
        rgb = load_rgb(p, 512)
        if is_norm:
            rgb = rgb.copy()
            rgb[..., 1] = 255 - rgb[..., 1]  # Flip OpenGL G -> DirectX G
        rgba = np.dstack([rgb, np.full((512, 512), 255, dtype=np.uint8)])
        mips = mip_count_for(512)
        raw = b"".join(m.tobytes() for m in gen_mips_rgba(rgba, rgb_srgb=bool(is_srgb), xy_normal=is_norm))
        crc = zlib.crc32(raw) & 0xFFFFFFFF
        comp = zlib.compress(raw, level=6)
        detail_blobs.append((512, mips, is_srgb, comp, len(raw), crc))
        detail_gpu_total += len(raw)
        report.append(
            f"  detail/{fname:18s}: 512px, mips={mips}, GPU={len(raw)/1048576.0:5.2f} MB, "
            f"pak={len(comp)/1048576.0:5.2f} MB, crc=0x{crc:08x}"
        )

    report.append(f"  Ultra total GPU (tier + 3 detail maps): {(tier_blobs[3][5] + detail_gpu_total)/1048576.0:.2f} MB")
    report.append("")
    report.extend(cov_lines)

    # Assemble pak with exact offsets
    header_size = 24
    table_size = len(mat_infos) + len(pal_bytes) + len(TIERS) * 32 + len(DETAILS) * 28
    cursor = header_size + table_size

    tier_toc = bytearray()
    for tile_px, mips, slices, has_norm, comp, raw_sz, crc in tier_blobs:
        tier_toc += struct.pack("<8I", tile_px, mips, slices, has_norm, cursor, len(comp), raw_sz, crc)
        cursor += len(comp)

    detail_toc = bytearray()
    for sz, mips, is_srgb, comp, raw_sz, crc in detail_blobs:
        detail_toc += struct.pack("<7I", sz, mips, is_srgb, cursor, len(comp), raw_sz, crc)
        cursor += len(comp)

    tables = bytes(mat_infos) + bytes(pal_bytes) + bytes(tier_toc) + bytes(detail_toc)
    table_crc = zlib.crc32(tables) & 0xFFFFFFFF
    header = struct.pack("<4s5I", b"AGTX", 1, len(MAT_ORDER), len(TIERS), len(DETAILS), table_crc)

    with open(out_pak, "wb") as f:
        f.write(header)
        f.write(tables)
        for tb in tier_blobs:
            f.write(tb[4])
        for db in detail_blobs:
            f.write(db[3])

    pak_mb = out_pak.stat().st_size / 1048576.0
    report.insert(7, f"Output pak: {out_pak.name} ({pak_mb:.2f} MB on disk, CRC32 tables=0x{table_crc:08x})")
    out_rep.write_text("\n".join(report) + "\n", encoding="utf-8")
    print("\n".join(report[:18]))
    print(f"... full report written to {out_rep} ({len(report)} lines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
