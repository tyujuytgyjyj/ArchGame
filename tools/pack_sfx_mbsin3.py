#!/usr/bin/env python3
"""
SINK MBSIN3 SFX Packer & Partitioner
Converts raw .ogg/.wav SFX clips from an input folder (e.g. data/audio/sfx/<cat>/<file>)
into split, SplitMix64-encrypted .mbsin3 archives: data/audio/sfx_part1..N.mbsin3.
"""
import argparse
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TARGET_RATE = 44100
MASTER_SEED = 0x51A6F00D
KEY_A = 0xA5C39E37
KEY_B = 0x7F4A7C15


def fnv1a_32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def mbsin3_crypt(data: bytes, master_seed: int, nonce: int, idx: int) -> bytes:
    state = (
        ((master_seed ^ KEY_A) & 0xFFFFFFFF)
        | ((((nonce ^ KEY_B ^ ((idx * 0x9E3779B9) & 0xFFFFFFFF)) & 0xFFFFFFFF)) << 32)
    )
    out = bytearray(len(data))
    i = 0
    n = len(data)
    while i < n:
        state = (state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
        z = state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
        z = (z ^ (z >> 31)) & 0xFFFFFFFFFFFFFFFF
        chunk = z.to_bytes(8, "little")
        for b in chunk:
            if i >= n:
                break
            out[i] = data[i] ^ b
            i += 1
    return bytes(out)


def decode_to_pcm16_mono(src: Path, rate: int) -> bytes:
    cmd = [
        "ffmpeg", "-y", "-v", "error",
        "-i", str(src),
        "-ac", "1",
        "-ar", str(rate),
        "-f", "s16le",
        "pipe:1",
    ]
    res = subprocess.run(cmd, capture_output=True)
    if res.returncode != 0:
        raise RuntimeError(f"ffmpeg failed on {src}: {res.stderr.decode(errors='ignore')}")
    return res.stdout


def write_archive(sub_tracks, out_p: Path):
    header_size = 24
    entry_size = 64
    data_offset = header_size + len(sub_tracks) * entry_size
    entries_bin = bytearray()
    payload_bin = bytearray()
    for idx, (name, sr, scount, pcm) in enumerate(sub_tracks):
        nonce = ((0x4A71E309 + idx * 0x27182817) ^ len(pcm)) & 0xFFFFFFFF
        crc = fnv1a_32(pcm)
        enc = mbsin3_crypt(pcm, MASTER_SEED, nonce, idx)
        name_bytes = name.encode("ascii")[:31].ljust(32, b"\x00")
        entries_bin += struct.pack(
            "<32sIIIIIIII",
            name_bytes,
            data_offset + len(payload_bin),
            len(enc),
            sr,
            scount,
            nonce,
            crc,
            0,
            0,
        )
        payload_bin += enc
    header = struct.pack("<8sIIII", b"MBSIN3\x00\x00", 1, 1, len(sub_tracks), MASTER_SEED)
    out_p.parent.mkdir(parents=True, exist_ok=True)
    with open(out_p, "wb") as f:
        f.write(header)
        f.write(entries_bin)
        f.write(payload_bin)
    print(f"Packed {len(sub_tracks)} encrypted SFX tracks -> {out_p} ({out_p.stat().st_size / (1024*1024):.2f} MB)")


def main():
    ap = argparse.ArgumentParser(description="Encrypt and split raw SFX clips into SINK .mbsin3 parts")
    ap.add_argument("--input", default=str(ROOT / "data" / "audio" / "sfx"), help="Input SFX root directory")
    ap.add_argument("--out-dir", default=str(ROOT / "data" / "audio"), help="Output directory for sfx_part*.mbsin3")
    ap.add_argument("--parts", type=int, default=4, help="Number of split .mbsin3 archive parts")
    args = ap.parse_args()

    in_dir = Path(args.input)
    out_dir = Path(args.out_dir)
    if not in_dir.is_dir():
        raise FileNotFoundError(f"Input SFX directory not found: {in_dir}")

    tracks = []
    for cat_dir in sorted(p for p in in_dir.iterdir() if p.is_dir()):
        cat = cat_dir.name
        files = sorted(f for f in cat_dir.iterdir() if f.is_file() and f.suffix.lower() in {".ogg", ".wav", ".mp3", ".flac"})
        for idx, fp in enumerate(files):
            pcm = decode_to_pcm16_mono(fp, TARGET_RATE)
            scount = len(pcm) // 2
            if scount == 0:
                continue
            track_name = f"{cat}_{idx:02d}"
            if len(track_name) > 31:
                raise ValueError(f"Track name too long for MBSIN3 (max 31 chars): {track_name}")
            tracks.append((track_name, TARGET_RATE, scount, pcm))

    if not tracks:
        raise RuntimeError(f"No audio clips found under {in_dir}")

    # Remove stale sfx_part*.mbsin3 before writing
    for old in out_dir.glob("sfx_part*.mbsin3"):
        old.unlink()

    parts = max(1, args.parts)
    per_part = (len(tracks) + parts - 1) // parts
    for p_idx in range(parts):
        sub = tracks[p_idx * per_part : (p_idx + 1) * per_part]
        if not sub:
            break
        write_archive(sub, out_dir / f"sfx_part{p_idx + 1}.mbsin3")


if __name__ == "__main__":
    main()
