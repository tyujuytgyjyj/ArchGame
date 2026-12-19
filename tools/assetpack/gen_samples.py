#!/usr/bin/env python3
"""Generate procedural sample GLB 2.0 assets for headless testing of tools/assetpack."""
import json, math, struct
from pathlib import Path
import numpy as np

def make_box(cx, cy, cz, sx, sy, sz):
    hx, hy, hz = sx * 0.5, sy * 0.5, sz * 0.5
    faces = [
        ((0,0,1),  [(-hx,-hy,hz),(hx,-hy,hz),(hx,hy,hz),(-hx,hy,hz)]),
        ((0,0,-1), [(hx,-hy,-hz),(-hx,-hy,-hz),(-hx,hy,-hz),(hx,hy,-hz)]),
        ((1,0,0),  [(hx,-hy,hz),(hx,-hy,-hz),(hx,hy,-hz),(hx,hy,hz)]),
        ((-1,0,0), [(-hx,-hy,-hz),(-hx,-hy,hz),(-hx,hy,hz),(-hx,hy,-hz)]),
        ((0,1,0),  [(-hx,hy,hz),(hx,hy,hz),(hx,hy,-hz),(-hx,hy,-hz)]),
        ((0,-1,0), [(-hx,-hy,-hz),(hx,-hy,-hz),(hx,-hy,hz),(-hx,-hy,hz)]),
    ]
    pos, nrm, idx = [], [], []
    for n, vs in faces:
        b = len(pos)
        for v in vs:
            pos.append((cx+v[0], cy+v[1], cz+v[2]))
            nrm.append(n)
        idx.extend([b, b+1, b+2, b, b+2, b+3])
    return np.array(pos, dtype=np.float32), np.array(nrm, dtype=np.float32), np.array(idx, dtype=np.uint32)

def write_glb(path: Path, parts, animations=None, has_skin=False):
    bin_buf = bytearray()
    buffer_views = []
    accessors = []
    meshes = []
    nodes = []
    materials = []

    def add_buf(raw: bytes, target=None):
        while len(bin_buf) % 4: bin_buf.append(0)
        off = len(bin_buf)
        bin_buf.extend(raw)
        bv = {"buffer": 0, "byteOffset": off, "byteLength": len(raw)}
        if target is not None: bv["target"] = target
        buffer_views.append(bv)
        return len(buffer_views) - 1

    for pi, (name, pos, nrm, idx, color) in enumerate(parts):
        mat_idx = len(materials)
        materials.append({"name": f"mat_{name}", "pbrMetallicRoughness": {"baseColorFactor": list(color), "metallicFactor": 0.2, "roughnessFactor": 0.6}})
        bv_p = add_buf(pos.tobytes(), 34962)
        bv_n = add_buf(nrm.tobytes(), 34962)
        bv_i = add_buf(idx.tobytes(), 34963)
        acc_p = len(accessors); accessors.append({"bufferView": bv_p, "componentType": 5126, "count": len(pos), "type": "VEC3", "min": pos.min(0).tolist(), "max": pos.max(0).tolist()})
        acc_n = len(accessors); accessors.append({"bufferView": bv_n, "componentType": 5126, "count": len(nrm), "type": "VEC3"})
        acc_i = len(accessors); accessors.append({"bufferView": bv_i, "componentType": 5125, "count": len(idx), "type": "SCALAR"})
        meshes.append({"name": f"mesh_{name}", "primitives": [{"attributes": {"POSITION": acc_p, "NORMAL": acc_n}, "indices": acc_i, "material": mat_idx}]})
        nodes.append({"name": name, "mesh": pi})

    gltf = {
        "asset": {"version": "2.0", "generator": "ArchGameSampleGen", "copyright": "Procedural Test Asset"},
        "scene": 0,
        "scenes": [{"nodes": list(range(len(nodes)))}],
        "nodes": nodes,
        "meshes": meshes,
        "materials": materials,
        "accessors": accessors,
        "bufferViews": buffer_views,
    }
    if has_skin:
        j0 = len(nodes); nodes.append({"name": "root_bone", "translation": [0, 0.9, 0], "children": [j0+1]})
        j1 = len(nodes); nodes.append({"name": "spine_bone", "translation": [0, 0.4, 0]})
        gltf["skins"] = [{"name": "humanoid_rig", "joints": [j0, j1]}]
    if animations:
        t_arr = np.array([0.0, 0.5, 1.0], dtype=np.float32)
        v_arr = np.array([[0,0,0],[0,0.08,0],[0,0,0]], dtype=np.float32)
        bv_t = add_buf(t_arr.tobytes()); bv_v = add_buf(v_arr.tobytes())
        acc_t = len(accessors); accessors.append({"bufferView": bv_t, "componentType": 5126, "count": 3, "type": "SCALAR", "min": [0.0], "max": [1.0]})
        acc_v = len(accessors); accessors.append({"bufferView": bv_v, "componentType": 5126, "count": 3, "type": "VEC3"})
        gltf["animations"] = [{"name": aname, "samplers": [{"input": acc_t, "output": acc_v}], "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]} for aname in animations]

    while len(bin_buf) % 4: bin_buf.append(0)
    gltf["buffers"] = [{"byteLength": len(bin_buf)}]
    jbytes = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    while len(jbytes) % 4: jbytes += b" "
    total = 12 + 8 + len(jbytes) + 8 + len(bin_buf)
    out = bytearray()
    out += struct.pack("<III", 0x46546C67, 2, total)
    out += struct.pack("<II", len(jbytes), 0x4E4F534A) + jbytes
    out += struct.pack("<II", len(bin_buf), 0x004E4942) + bin_buf
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(out)

def main():
    out = Path(__file__).resolve().parent / "test_data"
    # 1. Sample Humvee with 4 named wheels, headlights, exhaust
    write_glb(out / "low_poly_humvee_free.glb", [
        ("chassis",    *make_box(0, 1.0, 0, 2.2, 1.1, 4.8), (0.35, 0.34, 0.24, 1.0)),
        ("cab_glass",  *make_box(0, 1.7, 0.2, 1.9, 0.5, 2.0), (0.2, 0.35, 0.45, 0.4)),
        ("wheel_fl",   *make_box(-1.1, 0.48, -1.6, 0.35, 0.96, 0.96), (0.08, 0.08, 0.08, 1.0)),
        ("wheel_fr",   *make_box( 1.1, 0.48, -1.6, 0.35, 0.96, 0.96), (0.08, 0.08, 0.08, 1.0)),
        ("wheel_rl",   *make_box(-1.1, 0.48,  1.6, 0.35, 0.96, 0.96), (0.08, 0.08, 0.08, 1.0)),
        ("wheel_rr",   *make_box( 1.1, 0.48,  1.6, 0.35, 0.96, 0.96), (0.08, 0.08, 0.08, 1.0)),
        ("headlight_l",*make_box(-0.75, 1.05, -2.42, 0.25, 0.18, 0.08), (1.0, 0.95, 0.8, 1.0)),
        ("exhaust",    *make_box(0.8, 0.55, 2.42, 0.15, 0.15, 0.25), (0.2, 0.2, 0.2, 1.0)),
    ])
    # 2. Sample Aircraft with gear & control surfaces
    write_glb(out / "boeing_b-52_stratofortress_sample.glb", [
        ("fuselage",      *make_box(0, 0, 0, 3.4, 3.6, 48.0), (0.36, 0.38, 0.35, 1.0)),
        ("wing_main",     *make_box(0, 1.0, 0, 56.0, 0.8, 6.0), (0.34, 0.36, 0.34, 1.0)),
        ("aileron_left",  *make_box(-20.0, 1.0, -3.2, 8.0, 0.3, 1.2), (0.30, 0.32, 0.30, 1.0)),
        ("bomb_bay_door", *make_box(0, -1.8, -1.0, 2.4, 0.2, 8.0), (0.28, 0.30, 0.28, 1.0)),
        ("gear_front",    *make_box(0, -2.2, 12.0, 0.8, 1.4, 1.0), (0.1, 0.1, 0.1, 1.0)),
        ("glass_canopy",  *make_box(0, 1.8, 19.0, 2.2, 0.8, 3.0), (0.2, 0.3, 0.4, 0.35)),
    ])
    # 3. Sample AK-47 rifle
    write_glb(out / "ak_47_assault_rifle.glb", [
        ("receiver", *make_box(0, 0, 0, 0.04, 0.07, 0.32), (0.14, 0.14, 0.15, 1.0)),
        ("wood_stock", *make_box(0, -0.01, 0.26, 0.035, 0.08, 0.24), (0.45, 0.24, 0.10, 1.0)),
        ("muzzle",   *make_box(0, 0.01, -0.52, 0.02, 0.02, 0.34), (0.12, 0.12, 0.13, 1.0)),
        ("grip",     *make_box(0, -0.08, 0.06, 0.03, 0.10, 0.04), (0.35, 0.18, 0.08, 1.0)),
    ])
    # 4. Sample Rigged Humanoid with walk clip
    write_glb(out / "terrorist.glb", [
        ("torso", *make_box(0, 1.12, 0, 0.46, 0.62, 0.26), (0.20, 0.22, 0.18, 1.0)),
        ("head",  *make_box(0, 1.58, 0, 0.24, 0.26, 0.24), (0.65, 0.50, 0.40, 1.0)),
        ("legs",  *make_box(0, 0.42, 0, 0.38, 0.84, 0.22), (0.15, 0.15, 0.16, 1.0)),
    ], animations=["walk"], has_skin=True)
    # 5. Tree & Building samples to prove they are SKIPPED automatically!
    write_glb(out / "tropical_coconut_palm_3d_model_free.glb", [
        ("trunk", *make_box(0, 4, 0, 0.5, 8.0, 0.5), (0.4, 0.3, 0.2, 1.0)),
    ])
    write_glb(out / "military_aircraft_hangar.glb", [
        ("hangar_shell", *make_box(0, 8, 0, 40, 16, 50), (0.5, 0.5, 0.5, 1.0)),
    ])
    print(f"Generated 6 sample GLBs in {out}")

if __name__ == "__main__":
    main()
