#!/usr/bin/env python3
"""
SINK MBSIN3 Master Audio Packer
Builds two cleanly separated, encrypted, zero-latency, click-free external audio packs:
  1. data/audio/f16_avionics.mbsin3  (13 real F-16 Betty voices + real F-16 RWR + real AIM-9 seeker tones)
  2. data/audio/world_sfx.mbsin3     (real M61A1 Vulcan, F-16 jet/AB, F/A-18 sonic boom, AIM-9 launch,
                                      flare pop, GBU release, heavy explosions, real thunder)
"""
import math
import os
import struct
import subprocess
import tempfile
import wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BETTY_DIR = os.path.join(ROOT, "tools", "mbsin3_staging")
SFX_DIR = os.path.join(ROOT, "tools", "sfx_staging")
OUT_AVIONICS = os.path.join(ROOT, "data", "audio", "f16_avionics.mbsin3")
OUT_WORLD = os.path.join(ROOT, "data", "audio", "world_sfx.mbsin3")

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


def load_audio_mono(path: str, max_sec: float = 0.0, target_sr: int = TARGET_RATE):
    """Uses ffmpeg to cleanly decode any WAV/OGG to mono 16-bit PCM at target_sr with DC-offset removal."""
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
        tmp = tf.name
    try:
        cmd = ["ffmpeg", "-y", "-i", path, "-ac", "1", "-ar", str(target_sr), "-af", "highpass=f=24"]
        if max_sec > 0.0:
            cmd += ["-t", f"{max_sec:.3f}"]
        cmd += ["-c:a", "pcm_s16le", tmp]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with wave.open(tmp, "rb") as w:
            nframes = w.getnframes()
            raw = w.readframes(nframes)
        vals = struct.unpack(f"<{nframes}h", raw)
        return [v / 32768.0 for v in vals]
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)


def clean_oneshot(samples, peak=0.90, trim_thresh=0.008, fade_in_ms=3.0, fade_out_ms=18.0):
    """Trims leading silence for zero latency, removes DC, normalizes cleanly, and adds anti-click fades."""
    if not samples:
        return [0.0]
    lo = 0
    hi = len(samples) - 1
    while lo < hi and abs(samples[lo]) < trim_thresh:
        lo += 1
    while hi > lo and abs(samples[hi]) < trim_thresh * 0.5:
        hi -= 1
    pad_lo = int(0.004 * TARGET_RATE)
    pad_hi = int(0.015 * TARGET_RATE)
    lo = max(0, lo - pad_lo)
    hi = min(len(samples), hi + pad_hi)
    s = samples[lo:hi]
    if not s:
        return [0.0]
    mean = sum(s) / len(s)
    s = [x - mean for x in s]
    m = max(abs(x) for x in s)
    if m > 1e-6:
        g = peak / m
        s = [max(-1.0, min(1.0, x * g)) for x in s]
    fi = min(int(fade_in_ms * 0.001 * TARGET_RATE), len(s) // 4)
    fo = min(int(fade_out_ms * 0.001 * TARGET_RATE), len(s) // 4)
    for i in range(fi):
        s[i] *= i / float(max(1, fi))
    for i in range(fo):
        s[len(s) - 1 - i] *= i / float(max(1, fo))
    return s


def make_seamless_loop(samples, peak=0.86, xfade_sec=0.08):
    """Crossfades tail into head so looping audio has ZERO clicks, pops, or seam glitches."""
    if len(samples) < 256:
        return clean_oneshot(samples, peak=peak)
    mean = sum(samples) / len(samples)
    s = [x - mean for x in samples]
    n_xf = min(int(xfade_sec * TARGET_RATE), len(s) // 3)
    if n_xf > 8:
        out = s[:-n_xf]
        tail = s[-n_xf:]
        for i in range(n_xf):
            t = i / float(n_xf)
            # Equal-power crossfade
            wa = math.sin(t * math.pi * 0.5)
            wb = math.cos(t * math.pi * 0.5)
            out[i] = out[i] * wa + tail[i] * wb
        s = out
    m = max(abs(x) for x in s)
    if m > 1e-6:
        g = peak / m
        s = [max(-1.0, min(1.0, x * g)) for x in s]
    return s


def float_to_pcm16(samples) -> bytes:
    ints = [max(-32767, min(32767, int(round(x * 32767.0)))) for x in samples]
    return struct.pack(f"<{len(ints)}h", *ints)


def write_mbsin3(out_path: str, tracks):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    header_size = 24
    entry_size = 64
    data_offset = header_size + len(tracks) * entry_size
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

    header = struct.pack("<8sIIII", b"MBSIN3\x00\x00", 1, 1, len(tracks), MASTER_SEED)
    with open(out_path, "wb") as f:
        f.write(header)
        f.write(entries_bin)
        f.write(payload_bin)

    print(f"Packed {len(tracks):2d} encrypted tracks -> {out_path} ({os.path.getsize(out_path)/1024:.1f} KB)")
    for name, sr, scount, pcm in tracks:
        print(f"  - {name:18s} {scount/sr:5.2f}s  ({len(pcm)/1024:6.1f} KB)")


def main():
    # 1. F-16 Avionics Pack (13 real Betty voices + 3 real RWR tones + real AIM-9 seeker growl & lock)
    betty_map = [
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
    av_tracks = []
    for name, fn in betty_map:
        s = clean_oneshot(load_audio_mono(os.path.join(BETTY_DIR, fn)), peak=0.92)
        av_tracks.append((name, TARGET_RATE, len(s), float_to_pcm16(s)))

    # Real recorded F-16 AN/ALR-56M RWR tones + AIM-9 Sidewinder seeker growl
    for name, fn, is_loop, max_s in [
        ("rwr_search", "rwr-new.wav", False, 0.8),
        ("rwr_lock", "rwr-launch.wav", False, 1.0),
        ("rwr_launch", "rwr-sam-launch.wav", False, 1.0),
        ("aim9_growl", "aim-9-growl.wav", True, 2.2),
    ]:
        raw = load_audio_mono(os.path.join(SFX_DIR, fn), max_sec=max_s)
        s = make_seamless_loop(raw, peak=0.72, xfade_sec=0.09) if is_loop else clean_oneshot(raw, peak=0.78)
        av_tracks.append((name, TARGET_RATE, len(s), float_to_pcm16(s)))

    # AIM-9 IR Lock tone (pitch-shifted high harmonic clean loop derived from real aim-9-growl)
    with tempfile.NamedTemporaryFile(suffix=".wav", delete=False) as tf:
        tmp_lock = tf.name
    try:
        subprocess.run([
            "ffmpeg", "-y", "-i", os.path.join(SFX_DIR, "aim-9-growl.wav"),
            "-ac", "1", "-af", "asetrate=44100*1.85,aresample=22050,highpass=f=600",
            "-t", "1.4", "-c:a", "pcm_s16le", tmp_lock
        ], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        with wave.open(tmp_lock, "rb") as w:
            vals = struct.unpack(f"<{w.getnframes()}h", w.readframes(w.getnframes()))
        s_lock = make_seamless_loop([v / 32768.0 for v in vals], peak=0.76, xfade_sec=0.07)
        av_tracks.append(("aim9_lock", TARGET_RATE, len(s_lock), float_to_pcm16(s_lock)))
    finally:
        if os.path.exists(tmp_lock):
            os.remove(tmp_lock)

    write_mbsin3(OUT_AVIONICS, av_tracks)

    # 2. World & Combat Real SFX Pack (world_sfx.mbsin3)
    world_specs = [
        ("vulcan_loop",       "Vulcan.wav",           True,  0.0,  0.90, 0.025),
        ("jet_loop",          "roar-medium.wav",      True,  2.8,  0.84, 0.14),
        ("ab_loop",           "exhaust_loop.wav",     True,  2.5,  0.88, 0.12),
        ("sonic_boom",        "sonic_boom.wav",       False, 2.4,  0.95, 0.0),
        ("aim9_launch",       "missile.wav",          False, 2.2,  0.92, 0.0),
        ("flare_pop",         "flare.wav",            False, 0.7,  0.88, 0.0),
        ("gbu_release",       "gbu_release.wav",      False, 0.9,  0.86, 0.0),
        ("explosion_heavy",   "aircraft-explode.wav", False, 2.4,  0.94, 0.0),
        ("missile_explosion", "missile-explosion.wav",False, 1.8,  0.92, 0.0),
        ("thunder_real",      "thunder1.wav",         False, 3.8,  0.92, 0.0),
    ]
    w_tracks = []
    for name, fn, is_loop, max_s, pk, xf in world_specs:
        raw = load_audio_mono(os.path.join(SFX_DIR, fn), max_sec=max_s)
        s = make_seamless_loop(raw, peak=pk, xfade_sec=xf) if is_loop else clean_oneshot(raw, peak=pk)
        w_tracks.append((name, TARGET_RATE, len(s), float_to_pcm16(s)))

    write_mbsin3(OUT_WORLD, w_tracks)


if __name__ == "__main__":
    main()
