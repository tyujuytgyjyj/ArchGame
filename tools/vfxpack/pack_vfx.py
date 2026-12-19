import os, io, struct, zlib, zipfile
import numpy as np
from PIL import Image

def xor_stream(data: bytes, key: int) -> bytes:
    k = struct.pack('<I', key)
    out = bytearray(data)
    for i in range(len(out)):
        out[i] ^= k[i & 3]
    return bytes(out)

def load_tga_zip(zp, target_size):
    with zipfile.ZipFile(zp) as zf:
        tga = [n for n in zf.namelist() if n.lower().endswith('.tga')][0]
        im = Image.open(io.BytesIO(zf.read(tga))).convert('RGBA')
        if im.size != target_size:
            im = im.resize(target_size, Image.Resampling.LANCZOS)
        return im

def pack_6way_pair(rtb_path, lbf_path, tea_path, target_size, map_b_alpha_channel=1):
    """
    Packs 6-way volumetric lightmaps into Unity HDRP / UE5 2-texture RGBA format:
      MapA: R=+X (Right), G=+Y (Top),    B=-Z (Back),  A=Alpha (TEA.r)
      MapB: R=-X (Left),  G=-Y (Bottom), B=+Z (Front), A=Emission (TEA.g, ch=1) or AO (TEA.b, ch=2)
    """
    rtb = np.array(Image.open(rtb_path).convert('RGB').resize(target_size, Image.Resampling.LANCZOS))
    lbf = np.array(Image.open(lbf_path).convert('RGB').resize(target_size, Image.Resampling.LANCZOS))
    tea = np.array(Image.open(tea_path).convert('RGB').resize(target_size, Image.Resampling.LANCZOS))

    map_a = np.dstack([rtb[:, :, 0], rtb[:, :, 1], rtb[:, :, 2], tea[:, :, 0]])
    map_b = np.dstack([lbf[:, :, 0], lbf[:, :, 1], lbf[:, :, 2], tea[:, :, map_b_alpha_channel]])
    return Image.fromarray(map_a, 'RGBA'), Image.fromarray(map_b, 'RGBA')

def load_real_flame(path, target_size):
    im = Image.open(path).convert('RGBA')
    if im.size != target_size:
        im = im.resize(target_size, Image.Resampling.LANCZOS)
    arr = np.array(im)
    # Ensure clean alpha from flame luminance if alpha is fully opaque
    if arr[:, :, 3].min() == 255:
        arr[:, :, 3] = np.max(arr[:, :, :3], axis=2)
    return Image.fromarray(arr, 'RGBA')

def load_normal_sheet(path, target_size):
    im = Image.open(path).convert('RGBA')
    if im.size != target_size:
        im = im.resize(target_size, Image.Resampling.LANCZOS)
    return im

def tint_image(im, rt, gt, bt, alpha_boost=1.0):
    r, g, b, a = im.split()
    r = r.point(lambda v: min(255, int(v * rt)))
    g = g.point(lambda v: min(255, int(v * gt)))
    b = b.point(lambda v: min(255, int(v * bt)))
    if alpha_boost != 1.0:
        a = a.point(lambda v: min(255, int(v * alpha_boost)))
    return Image.merge('RGBA', (r, g, b, a))

def build_water_droplets_2x2():
    atlas = Image.new('RGBA', (1024, 1024), (0, 0, 0, 0))
    files = ['kenney_smoke_04.png', 'kenney_smoke_07.png', 'kenney_dirt_02.png', 'kenney_circle_05.png']
    for idx, fn in enumerate(files):
        im = Image.open('/tmp/vfx_preview/' + fn).convert('RGBA').resize((512, 512), Image.Resampling.LANCZOS)
        r, g, b, a = im.split()
        if a.getextrema() == (255, 255):
            lum = im.convert('L')
            im = Image.merge('RGBA', (Image.new('L', (512, 512), 220),
                                      Image.new('L', (512, 512), 242),
                                      Image.new('L', (512, 512), 255), lum))
        else:
            im = tint_image(im, 0.86, 0.96, 1.0)
        atlas.paste(im, ((idx % 2) * 512, (idx // 2) * 512))
    return atlas

def write_svfx_pak(out_path, xor_key, sheets):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    entries, blobs, crc = [], [], 0
    for im, cols, rows, fcount in sheets:
        raw = im.tobytes('raw', 'RGBA')
        crc = zlib.crc32(raw, crc) & 0xFFFFFFFF
        zdata = zlib.compress(raw, level=9)
        enc = xor_stream(zdata, xor_key)
        entries.append((im.width, im.height, cols, rows, fcount, len(enc)))
        blobs.append(enc)
    hdr = struct.pack('<4sIIIIIII', b'SVFX', 1, len(sheets), xor_key, crc, 0, 0, 0)
    with open(out_path, 'wb') as f:
        f.write(hdr)
        for e in entries:
            f.write(struct.pack('<IIIIII', *e))
        for b in blobs:
            f.write(b)
    sz = os.path.getsize(out_path)
    vram = sum(im.width * im.height * 4 for im, _, _, _ in sheets)
    print(f"  {out_path:42s}  sheets={len(sheets)}  disk={sz/1024/1024:5.2f} MB  VRAM={vram/1024/1024:5.2f} MB  crc=0x{crc:08x}")
    return sz, vram

print("=== Packing SINK Phase 15 Real 6-Way Volumetric & Houdini Multi-PAK VFX ===")
tot_disk = tot_vram = 0

# 1. Fire & Explosions (slots 0, 1, 2): 144-frame 6-Way Explosion + 64-frame Real Houdini Flame02
expl_a, expl_b = pack_6way_pair(
    '/tmp/vfx_real/Expl_RTB.jpg', '/tmp/vfx_real/Expl_LBF.jpg', '/tmp/vfx_real/Expl_TEA.jpg',
    (1800, 1800), map_b_alpha_channel=1
)
flame02 = load_real_flame('/tmp/vfx_real/Flame02_16x4.png', (1600, 800))
d, v = write_svfx_pak('data/effects/fire/fire_explosions.pak', 0xF1AE2026, [
    (expl_a,  12, 12, 144),
    (expl_b,  12, 12, 144),
    (flame02, 16,  4,  64),
])
tot_disk += d; tot_vram += v

# 2. Smoke Plumes (slots 3, 4): 4K-sourced 6-Way Volumetric Smoke/Dust Clouds (8 distinct puffs)
clouds_a, clouds_b = pack_6way_pair(
    '/tmp/vfx_real/Clouds_RTB.jpg', '/tmp/vfx_real/Clouds_LBF.jpg', '/tmp/vfx_real/Clouds_TEA.jpg',
    (1536, 1536), map_b_alpha_channel=2
)
d, v = write_svfx_pak('data/effects/smoke/smoke_plumes.pak', 0x5A0C2026, [
    (clouds_a, 2, 4, 8),
    (clouds_b, 2, 4, 8),
])
tot_disk += d; tot_vram += v

# 3. Dust & Collapse (slots 5, 6): 64-frame Real Houdini WispySmoke03b + Matching Normal Map
wispy_c = load_real_flame('/tmp/vfx_real/WispySmoke03b_8x8.png', (1024, 1024))
wispy_n = load_normal_sheet('/tmp/vfx_real/WispySmoke03b_8x8_N.png', (1024, 1024))
d, v = write_svfx_pak('data/effects/dust/dust_collapse.pak', 0xD0572026, [
    (wispy_c, 8, 8, 64),
    (wispy_n, 8, 8, 64),
])
tot_disk += d; tot_vram += v

# 4. Water Spray & Droplets (slots 7, 8): 64-frame WispySmoke01 Mist + 512px Crisp Droplets
im_water_mist = tint_image(load_tga_zip('/tmp/vfx_preview/water_wispy01.zip', (1536, 1536)), 0.88, 0.96, 1.0, 1.05)
im_water_drop = build_water_droplets_2x2()
d, v = write_svfx_pak('data/effects/water/water_spray.pak', 0x7A7E2026, [
    (im_water_mist, 8, 8, 64),
    (im_water_drop, 2, 2, 4),
])
tot_disk += d; tot_vram += v

print(f"TOTAL: disk = {tot_disk/1024/1024:.2f} MB  ({tot_disk:,d} bytes),  GPU VRAM = {tot_vram/1024/1024:.2f} MB")
