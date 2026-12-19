#!/usr/bin/env python3
"""
SINK MBSIN3 Encrypted Audio Archive Packer
Packs authentic F-16 Betty voice warnings + synthesized AN/ALR-56M RWR tones
into an external encrypted .mbsin3 binary archive (data/audio/f16_avionics.mbsin3).
"""
import math
import os
import struct
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STAGING = os.path.join(ROOT, "tools", "mbsin3_staging")
OUT_PATH = os.path.join(ROOT, "data", "audio", "f16_avionics.mbsin3")

TARGET_RATE = 22050
MASTER_SEED = 0x51A6F16C
KEY_A = 0xA5C39E37
KEY_B = 0x7F4A7C15


def fnv1a_32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def mbsin3_crypt(data: bytes, master_seed: int, nonce: int, idx: int) -> bytes:
    """Symmetric stream cipher (SplitMix64 keystream) matching C++ Mbsin3Archive."""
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


def read_wav_mono_float(path: str):
    with wave.open(path, "rb") as w:
        ch = w.getnchannels()
        sw = w.getsampwidth()
        sr = w.getframerate()
        nframes = w.getnframes()
        raw = w.readframes(nframes)
    if sw == 2:
        vals = struct.unpack(f"<{nframes * ch}h", raw)
        scale = 1.0 / 32768.0
    elif sw == 1:
        vals = [b - 128 for b in raw]
        scale = 1.0 / 128.0
    elif sw == 3:
        vals = []
        for i in range(0, len(raw), 3):
            v = raw[i] | (raw[i + 1] << 8) | (raw[i + 2] << 16)
            if v & 0x800000:
                v -= 0x1000000
            vals.append(v)
        scale = 1.0 / 8388608.0
    else:
        raise ValueError(f"Unsupported sample width {sw} in {path}")
    if ch == 1:
        mono = [v * scale for v in vals]
    else:
        mono = [sum(vals[i : i + ch]) * (scale / ch) for i in range(0, len(vals), ch)]
    return mono, sr


def resample_linear(samples, src_sr: int, dst_sr: int):
    if src_sr == dst_sr:
        return samples
    ratio = src_sr / float(dst_sr)
    dst_len = max(1, int(len(samples) / ratio))
    out = [0.0] * dst_len
    n = len(samples)
    for i in range(dst_len):
        pos = i * ratio
        i0 = int(pos)
        frac = pos - i0
        i1 = min(i0 + 1, n - 1)
        out[i] = samples[i0] * (1.0 - frac) + samples[i1] * frac
    return out


def trim_and_normalize(samples, peak=0.92):
    # Trim leading/trailing silence
    thresh = 0.004
    lo = 0
    hi = len(samples) - 1
    while lo < hi and abs(samples[lo]) < thresh:
        lo += 1
    while hi > lo and abs(samples[hi]) < thresh:
        hi -= 1
    pad = int(0.015 * TARGET_RATE)
    lo = max(0, lo - pad)
    hi = min(len(samples), hi + pad)
    s = samples[lo:hi]
    if not s:
        return [0.0]
    m = max(abs(x) for x in s)
    if m > 1e-6:
        g = peak / m
        s = [max(-1.0, min(1.0, x * g)) for x in s]
    return s


def float_to_pcm16(samples) -> bytes:
    ints = [max(-32767, min(32767, int(round(x * 32767.0)))) for x in samples]
    return struct.pack(f"<{len(ints)}h", *ints)


def synth_rwr_search():
    """Authentic AN/ALR-56M RWR new-contact search chirp (short crisp 1.4 kHz dual-blip)."""
    dur = 0.14
    n = int(dur * TARGET_RATE)
    out = []
    for i in range(n):
        t = i / TARGET_RATE
        env = 1.0 if (t < 0.045 or (0.075 < t < 0.125)) else 0.0
        # Soft clickless envelope
        v = (math.sin(2 * math.pi * 1380.0 * t) * 0.75 + math.sin(2 * math.pi * 2760.0 * t) * 0.25) * env * 0.65
        out.append(v)
    return out


def synth_rwr_lock():
    """Authentic F-16 RWR radar lock-on tone (rapid pulsed 1.65 kHz tone)."""
    dur = 0.36
    n = int(dur * TARGET_RATE)
    out = []
    for i in range(n):
        t = i / TARGET_RATE
        pulse = 1.0 if ((t * 16.0) % 1.0) < 0.55 else 0.0
        v = (math.sin(2 * math.pi * 1650.0 * t) * 0.8 + math.sin(2 * math.pi * 3300.0 * t) * 0.2) * pulse * 0.72
        out.append(v)
    return out


def synth_rwr_launch():
    """Authentic F-16 RWR missile launch warble (alternating 950 Hz / 1850 Hz urgent alarm)."""
    dur = 0.48
    n = int(dur * TARGET_RATE)
    out = []
    phase = 0.0
    for i in range(n):
        t = i / TARGET_RATE
        freq = 1850.0 if ((t * 10.0) % 1.0) < 0.5 else 950.0
        phase += 2 * math.pi * freq / TARGET_RATE
        v = (math.sin(phase) * 0.8 + math.sin(phase * 2.0) * 0.18) * 0.78
        out.append(v)
    return out


TRACK_MAP = [
    ("pull_up", "PullUp.wav"),
    ("over_g", "OverG.wav"),
    ("g_over_limit", "GOverLimit.wav"),
    ("aoa_over", "AngleOfAttackOverLimit.wav"),
    ("max_aoa", "MaximumAngleOfAttack.wav"),
    ("max_speed", "MaximumSpeed.wav"),
    ("min_speed", "MinimumSpeed.wav"),
    ("bingo_fuel", "BingoFuel.wav"),
    ("bingo", "Bingo.wav"),
    ("gear_down", "GearDown.wav"),
    ("gear_up", "GearUp.wav"),
    ("warning", "WarningWarning.wav"),
    ("stall_horn", "stallhorn.wav"),
]


def main():
    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    tracks = []

    for name, wav_file in TRACK_MAP:
        path = os.path.join(STAGING, wav_file)
        samples, sr = read_wav_mono_float(path)
        samples = resample_linear(samples, sr, TARGET_RATE)
        samples = trim_and_normalize(samples, peak=0.92)
        pcm = float_to_pcm16(samples)
        tracks.append((name, TARGET_RATE, len(samples), pcm))

    # Add authentic synthesized F-16 AN/ALR-56M RWR tones
    for name, fn in [
        ("rwr_search", synth_rwr_search),
        ("rwr_lock", synth_rwr_lock),
        ("rwr_launch", synth_rwr_launch),
    ]:
        s = fn()
        pcm = float_to_pcm16(s)
        tracks.append((name, TARGET_RATE, len(s), pcm))

    header_size = 24
    entry_size = 64
    table_size = len(tracks) * entry_size
    data_offset = header_size + table_size

    entries_bin = bytearray()
    payload_bin = bytearray()

    for idx, (name, sr, scount, pcm) in enumerate(tracks):
        nonce = ((0x31415926 + idx * 0x27182817) ^ len(pcm)) & 0xFFFFFFFF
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

    header = struct.pack(
        "<8sIIII",
        b"MBSIN3\x00\x00",
        1,          # version
        1,          # flags: bit 0 = encrypted
        len(tracks),
        MASTER_SEED,
    )

    with open(OUT_PATH, "wb") as f:
        f.write(header)
        f.write(entries_bin)
        f.write(payload_bin)

    total_kb = os.path.getsize(OUT_PATH) / 1024.0
    print(f"Packed {len(tracks)} encrypted tracks into {OUT_PATH} ({total_kb:.1f} KB)")
    for name, sr, scount, pcm in tracks:
        print(f"  - {name:16s}  {scount / sr:.2f}s  ({len(pcm) / 1024.0:.1f} KB)")


if __name__ == "__main__":
    main()
