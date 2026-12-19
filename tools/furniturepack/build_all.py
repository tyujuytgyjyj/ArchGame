"""Generate the whole pack: ACPR files (ext + base), .vox files, catalog.json, materials_extra.json.

    python tools/furniturepack/build_all.py [--out <pack root>]
"""
import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np

import analysis as AN
import assets_all
import export as EX
import palette as PL
import registry as RG


def build_everything(root):
    out = os.path.join(root, "tools", "furniturepack", "output")
    os.makedirs(os.path.join(out, "vox"), exist_ok=True)
    builts, tid = [], 0
    spec_templates = {}
    for aid in RG.ORDER:
        sp = RG.ASSETS[aid]
        ids = []
        for k in range(len(RG.variants_of(sp))):
            b = RG.build(sp, k)
            b.template_id = tid
            builts.append(b)
            ids.append(tid)
            tid += 1
        spec_templates[aid] = ids
    names = [b.name for b in builts]
    assert len(set(names)) == len(names), "duplicate template names"
    EX.write_acpr(os.path.join(out, "furniture_ext.props.bin"), builts, "ext")
    EX.write_acpr(os.path.join(out, "furniture_base.props.bin"), builts, "base")
    for b in builts:
        EX.write_vox(os.path.join(out, "vox", b.name + ".vox"), b, "ext")
    EX.write_materials_extra(os.path.join(root, "materials_extra.json"))

    variants = [EX.entry(b, b.template_id) for b in builts]
    for v in variants:
        sc = v["mass_real_kg"] / v["mass_base_kg"] if v["mass_base_kg"] > 0 else 1.0
        v["mass_scale_for_base"] = round(sc, 3)      # multiply body mass by this when using the base file
    assets = [EX.spec_entry(RG.ASSETS[a], spec_templates[a]) for a in RG.ORDER]
    catalog = {
        "format": "furniturepack-catalog-1",
        "voxel_size_m": 0.125,
        "axes": "template arrays are [y][z][x]; x = depth (front faces +x, back at x = 0), y = up, z = width",
        "yaw_convention": "engine: template +x maps to world (cos yaw, -sin yaw); pivot = footprint centre at y = 0",
        "files": {"ext": "output/furniture_ext.props.bin", "base": "output/furniture_base.props.bin",
                  "vox": "output/vox/<template name>.vox (ext palette)"},
        "palette": {"base_entries": PL.BASE_COUNT, "furniture_first": PL.EXTRA_FIRST, "furniture_last": PL.EXTRA_LAST,
                    "free_after": [PL.EXTRA_LAST + 1, 255]},
        "instance_flags": {"1": "static (anchored until hit)", "2": "dynamic (free rigid body)"},
        "template_order": names,
        "assets": assets,
        "variants": variants,
    }
    json.dump(catalog, open(os.path.join(out, "catalog.json"), "w"), indent=1)
    return builts, catalog


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.abspath(os.path.join(HERE, "..", "..")))
    a = ap.parse_args()
    bl, cat = build_everything(a.out)
    print(f"{len(cat['assets'])} assets, {len(bl)} variants, {sum(int(np.count_nonzero(b.a)) for b in bl)} voxels")
