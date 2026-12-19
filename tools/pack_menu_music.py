#!/usr/bin/env python3
"""
SINK MBSIN3 Menu Music Packer
Converts an audio file (e.g. trailer/menu music MP3) into segmented,
SplitMix64-encrypted PCM chunks inside data/audio/menu_music.mbsin3.
"""
import argparse
import os
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TARGET_RATE = 44100
MASTER_SEED = 0x51A6B603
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
        "-af", "loudnorm=I=-16:TP=-1.5:LRA=11",
        "-f", "s16le",
        "pipe:1",
    ]
    res = subprocess.run(cmd, capture_output=True)
    if res.returncode != 0:
        raise RuntimeError(f"ffmpeg failed: {res.stderr.decode(errors='ignore')}")
    return res.stdout


def main():
    ap = argparse.ArgumentParser(description="Pack menu music into segmented encrypted .mbsin3")
    ap.add_argument("input", help="Input audio file (.mp3/.wav/.ogg)")
    ap.add_argument("--out", default=str(ROOT / "data" / "audio" / "menu_music.mbsin3"))
    ap.add_argument("--segments", type=int, default=12)
    ap.add_argument("--parts", type=int, default=3)
    args = ap.parse_args()

    raw_pcm = decode_to_pcm16_mono(Path(args.input), TARGET_RATE)
    total_samples = len(raw_pcm) // 2
    samples = list(struct.unpack(f"<{total_samples}h", raw_pcm))

    # Gentle 0.8s fade-in at start and 1.5s fade-out at end for smooth looping
    fi = min(int(0.8 * TARGET_RATE), total_samples // 4)
    fo = min(int(1.5 * TARGET_RATE), total_samples // 4)
    for i in range(fi):
        samples[i] = int(samples[i] * (i / float(fi)))
    for i in range(fo):
        idx = total_samples - 1 - i
        samples[idx] = int(samples[idx] * (i / float(fo)))

    seg_count = max(1, args.segments)
    seg_len = (total_samples + seg_count - 1) // seg_count
    tracks = []
    for s in range(seg_count):
        a = s * seg_len
        b = min(total_samples, a + seg_len)
        if a >= total_samples:
            break
        chunk = samples[a:b]
        pcm_bytes = struct.pack(f"<{len(chunk)}h", *chunk)
        tracks.append((f"menu_seg_{s:02d}", TARGET_RATE, len(chunk), pcm_bytes))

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
        print(f"Packed {len(sub_tracks)} encrypted segments -> {out_p} ({out_p.stat().st_size / (1024*1024):.2f} MB)")

    base_out = Path(args.out)
    parts = max(1, args.parts)
    if parts == 1:
        write_archive(tracks, base_out)
    else:
        per_part = (len(tracks) + parts - 1) // parts
        for p_idx in range(parts):
            sub = tracks[p_idx * per_part : (p_idx + 1) * per_part]
            if not sub:
                break
            part_path = base_out.with_name(f"{base_out.stem}_part{p_idx + 1}{base_out.suffix}")
            write_archive(sub, part_path)


if __name__ == "__main__":
    main()
