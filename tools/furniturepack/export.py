"""Writers: props.bin-compatible ACPR files, MagicaVoxel .vox, materials_extra.json, catalog entries."""
import json
import os
import struct

import numpy as np

import analysis as AN
import palette as PL

VSIZE = 0.0625
RLE_DT = np.dtype([("v", "u1"), ("n", "<u2")])


def rle_encode(flat):
    """Identical to tools/citygen/voxio.rle_encode: runs of (u8 value, u16 length)."""
    flat = np.ascontiguousarray(flat, dtype=np.uint8)
    n = len(flat)
    idx = np.flatnonzero(flat[1:] != flat[:-1]) + 1
    starts = np.concatenate(([0], idx))
    lens = np.diff(np.concatenate((starts, [n])))
    vals = flat[starts]
    rv, rl = [], []
    for v, l in zip(vals, lens):
        l = int(l)
        while l > 65535:
            rv.append(int(v)); rl.append(65535); l -= 65535
        rv.append(int(v)); rl.append(l)
    rec = np.empty(len(rv), dtype=RLE_DT)
    rec["v"] = rv
    rec["n"] = rl
    return rec.tobytes()


def rle_decode(data, n):
    rec = np.frombuffer(data, dtype=RLE_DT)
    out = np.repeat(rec["v"], rec["n"].astype(np.int64))
    assert len(out) == n
    return out


def remap(a, mode):
    return PL.LUT_BASE[a] if mode == "base" else a


def write_acpr(path, builts, mode):
    """Same byte layout as voxio.write_props (docs/WORLD_FORMAT.md, props.bin 'ACPR' v1), 0 instances.
    Template order == builts order, so template id == index in catalog.json."""
    with open(path, "wb") as f:
        f.write(b"ACPR")
        f.write(struct.pack("<III", 1, len(builts), 0))
        for b in builts:
            a = remap(b.a, mode)
            a = np.repeat(np.repeat(np.repeat(a, 2, axis=0), 2, axis=1), 2, axis=2)
            sy, sz, sx = a.shape
            rle = rle_encode(a.ravel())
            nb = b.name.encode("ascii")[:31]
            f.write(struct.pack("<32sfHHHHffII", nb, VSIZE, sx, sy, sz, 0, b.pivot[0] * 2.0, b.pivot[1] * 2.0,
                                int(np.count_nonzero(a)), len(rle)))
            f.write(rle)


def read_acpr(path):
    """Minimal reader mirroring WorldData.cpp; used by the round-trip test."""
    d = open(path, "rb").read()
    assert d[:4] == b"ACPR"
    ver, nt, ni = struct.unpack_from("<III", d, 4)
    off = 16
    out = []
    for _ in range(nt):
        name, vs, sx, sy, sz, fl, px, pz, solid, rb = struct.unpack_from("<32sfHHHHffII", d, off)
        off += struct.calcsize("<32sfHHHHffII")
        arr = rle_decode(d[off:off + rb], sx * sy * sz).reshape(sy, sz, sx)
        off += rb
        out.append(dict(name=name.split(b"\0")[0].decode(), vsize=vs, shape=(sx, sy, sz), flags=fl,
                        pivot=(px, pz), solid=solid, a=arr))
    assert off + ni * 24 == len(d)
    return out


# ------------------------------------------------------------------ .vox ----
def write_vox(path, built, mode="ext"):
    """MagicaVoxel .vox (v150). Our (x depth, y up, z width) -> vox (x, y = z, z = y).
    Palette: vox colour index i (1..255) == our palette index i (rgba[i-1])."""
    a = remap(built.a, mode)
    sy, sz, sx = a.shape
    ys, zs, xs = np.nonzero(a)
    n = len(ys)
    xyzi = bytearray(struct.pack("<I", n))
    for y, z, x in zip(ys, zs, xs):
        xyzi += struct.pack("<BBBB", int(x), int(z), int(y), int(a[y, z, x]))
    pal = PL.BASE_PALETTE if mode == "base" else PL.PAL
    rgba = bytearray()
    for i in range(1, 257):
        if i < len(pal):
            r, g, b = pal[i][2]
            rgba += bytes((r, g, b, 255))
        else:
            rgba += bytes((255, 0, 255, 255))

    def chunk(cid, content, children=b""):
        return cid + struct.pack("<II", len(content), len(children)) + content + children

    size = chunk(b"SIZE", struct.pack("<III", sx, sz, sy))
    xyzi_c = chunk(b"XYZI", bytes(xyzi))
    rgba_c = chunk(b"RGBA", bytes(rgba))
    main = chunk(b"MAIN", b"", size + xyzi_c + rgba_c)
    with open(path, "wb") as f:
        f.write(b"VOX " + struct.pack("<I", 150) + main)


def read_vox_count(path):
    d = open(path, "rb").read()
    assert d[:4] == b"VOX "
    i = d.index(b"XYZI")
    return struct.unpack_from("<I", d, i + 12)[0]


# --------------------------------------------------------- materials_extra ---
def write_materials_extra(path):
    doc = {
        "_comment": "Additions proposed by the furniture pack. The existing material table (20 entries, ids 0..19) and "
                    "palette entries 0..207 are NOT changed. Merge these into materials.py/materials.bin to enable the "
                    "'ext' output; the 'base' output needs none of it.",
        "format": "same fields as docs/WORLD_FORMAT.md materials.bin: id, name, density (effective kg/m3 for a 12.5 cm voxel), "
                  "hardness, strength, flammability, soundClass, debris",
        "soundClass": {"0": "concrete", "1": "brick", "2": "glass", "3": "metal", "4": "wood", "5": "soft"},
        "debris": {"0": "dust", "1": "chunks", "2": "shatter", "3": "splinter", "4": "bend", "5": "leaves"},
        "materials": [],
        "palette_first_index": PL.EXTRA_FIRST,
        "palette_last_index": PL.EXTRA_LAST,
        "palette_free_after": [PL.EXTRA_LAST + 1, 255],
        "palette": [],
    }
    for (i, n, d, h, s, f, snd, deb, fb) in PL.EXTRA_MATERIALS:
        doc["materials"].append(dict(id=i, name=n, density=d, hardness=h, strength=s, flammability=f,
                                     soundClass=snd, debris=deb, fallback_material=fb,
                                     rationale=RATIONALE[n]))
    for k, (name, mat, rgb, em, rough, flags) in enumerate(PL.EXTRA_PALETTE):
        idx = PL.EXTRA_FIRST + k
        doc["palette"].append(dict(index=idx, name=name, material=mat,
                                   material_name=PL.ALL_MATERIALS[mat]["name"], rgb=list(rgb), emissive=em,
                                   roughness=rough, flags=flags,
                                   base_mode_index=int(PL.LUT_BASE[idx]),
                                   base_mode_name=PL.BASE_PALETTE[int(PL.LUT_BASE[idx])][0]))
    json.dump(doc, open(path, "w"), indent=1)
    return doc


RATIONALE = {
    "wood_panel": "18 mm chipboard/MDF panel inside a 125 mm voxel: 650 kg/m3 * 18/125 + hardware -> ~120 kg/m3",
    "steel_tube": "3 cm square tube (2 mm wall) legs/frames: ~260 kg/m3 effective in a 125 mm voxel",
    "foam_cushion": "PU foam (30-40 kg/m3) with a cover; mattresses and cushions",
    "leather": "upholstery leather over foam",
    "ceramic": "1.2 cm sanitary ceramic shell (toilet, sink, bath)",
    "plastic_casing": "2-3 mm ABS casings of electronics, bins, printers",
    "paper_books": "packed pages: book density ~700 kg/m3, ~60% fill on a shelf -> 420",
    "laminate": "38 mm worktop board / office desk top",
    "cardboard": "corrugated carton with light contents (empty-ish); loaded cartons use paper_books",
    "textile_thin": "rugs, curtains, towels: 1-2 cm of fabric inside a 125 mm voxel (~1.5 kg/m2 -> 15 kg/m3)",
    "plastic_thin": "2-3 mm moulded plastic or sheet-metal panels (bins, shelf boards, whiteboards): ~40 kg/m3",
}


# ----------------------------------------------------------- catalog entry ---
def entry(b, template_id):
    sp = b.spec
    sx, sy, sz = b.shape_xyz
    ext_mass = AN.mass_kg(b.a, "ext")
    base_mass = AN.mass_kg(PL.LUT_BASE[b.a], "base")
    frags, tiny = AN.fragment_estimate(b.a, b.part)
    mats = AN.material_counts(b.a, "ext")
    return {
        "template_id": template_id,
        "name": b.name,
        "asset_id": sp.id,
        "variant": b.k,
        "scheme": b.scheme,
        "category": sp.category,
        "size_vox": {"x_depth": sx, "y_height": sy, "z_width": sz},
        "size_m": {"depth": round(sx * VSIZE, 3), "height": round(sy * VSIZE, 3), "width": round(sz * VSIZE, 3)},
        "footprint_vox": [sx, sz],
        "height_vox": sy,
        "pivot_vox": [b.pivot[0], b.pivot[1]],
        "front": "+x",
        "voxels": int(np.count_nonzero(b.a)),
        "volume_fill": round(float(np.count_nonzero(b.a)) / (sx * sy * sz), 3),
        "mass_ext_kg": round(ext_mass, 1),
        "mass_base_kg": round(base_mass, 1),
        "mass_real_kg": b.params.get("_mass", sp.mass),
        "materials": mats,
        "parts": int(b.nparts) if hasattr(b, "nparts") else int(len(np.unique(b.part[b.part > 0]))),
        "est_fragments": frags,
        "est_fragments_weak_removed": AN.weak_split_pieces(b.a),
        "tiny_voxels": tiny,
        "surface_top_vox": b.tags.get("surface"),
    }


def spec_entry(sp, template_ids):
    return {
        "id": sp.id, "name": sp.name, "category": sp.category, "group": sp.group or sp.id,
        "room_types": sp.rooms, "building_types": sp.bt,
        "placement": {
            "wall": sp.wall,                     # wall: back against a wall; corner; free; wall_mount; ceiling
            "against_wall": sp.wall in ("wall", "corner", "wall_mount"),
            "corner": sp.wall == "corner",
            "clearance_front_cm": sp.clearance_cm,
            "allowed_rotations_deg": list(sp.rotations),
            "min_room_m2": sp.min_room_m2,
            "stack_on": list(sp.stack_on),
            "provides_surface": sp.surface,
            "mount_height_cm": sp.mount_y_cm,
            "weight": sp.placement_weight,
        },
        "nominal_dims_cm": {"width": sp.dims_cm[0], "height": sp.dims_cm[1], "depth": sp.dims_cm[2]},
        "mass_real_kg": sp.mass,
        "default_instance_flags": sp.default_flags,
        "scheme_set": sp.sset,
        "templates": template_ids,
        "notes": sp.notes,
    }
