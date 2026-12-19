#!/usr/bin/env python3
"""ArchGame city generator: builds the 8 x 8 km coastal city as voxel data.

Usage:
    python citygen.py --out ../../world                  # full city
    python citygen.py --out /tmp/w --area -800,300,-200,900   # quick test area (engine x0,z0,x1,z1)
    python citygen.py --out ../../world --density 0.6 --workers 6

Requires Python 3.9+ and numpy. No Blender needed. Output files are described in
docs/WORLD_FORMAT.md; the engine loads them directly.
"""

import argparse
import json
import multiprocessing as mp
import os
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import numpy as np  # noqa: E402

import buildings as B  # noqa: E402
import layout as L  # noqa: E402
import materials  # noqa: E402
import props as PR  # noqa: E402
import terrain as T  # noqa: E402
import voxio  # noqa: E402

GENERATOR_VERSION = "citygen 2.0"


def log(msg):
    print(msg, flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(HERE, "..", "..", "world"))
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--density", type=float, default=1.0, help="0.3..1.0: fewer towers / houses when lower")
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    ap.add_argument("--area", default=None, help="x0,z0,x1,z1 in metres: only generate this rectangle")
    ap.add_argument("--previews", action="store_true", help="write preview PNGs (map + sample buildings)")
    ap.add_argument("--allow-errors", action="store_true", help="write the world even if validation fails")
    args = ap.parse_args()

    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    area = tuple(float(v) for v in args.area.split(",")) if args.area else None
    t_start = time.time()

    log(f"[1/7] materials + palette ({len(materials.PALETTE)} entries)")
    materials.write_materials_file(os.path.join(out, "materials.bin"))

    log("[2/7] terrain heightmap 4097 x 4097 (2 m)")
    t = time.time()
    hm = T.Heightmap()
    log(f"      {time.time() - t:.1f} s")

    log("[3/7] layout: roads, blocks, lots, buildings, airbase, marina, bridges")
    t = time.time()
    lay = L.Layout(args.seed, density=max(0.2, min(1.0, args.density)), area=area, log=log)
    lay.build_roads()
    lay.build_lots()
    lay.apply_to_heightmap(hm)
    lay.assign_buildings(hm)
    lay.finish_pois()
    for (x0, z0, x1, z1, zone) in lay.green:
        hm.paint_rect(x0, z0, x1, z1, T.SURF_PARK)
    log(f"      {time.time() - t:.1f} s")

    log(f"[4/7] building archetypes ({len(lay.buildings)} structures)")
    t = time.time()
    specs = lay.buildings
    lods, extra = [], []
    regions = {}
    total_ops = 0
    for i, b in enumerate(specs):
        ops, lod, floors, top = B.build(b)
        total_ops += len(ops)
        ox, oy, oz = voxio.building_origin(b)
        mn = ops[:, :3].min(axis=0)
        mx = ops[:, 3:6].max(axis=0)
        aabb = (int(ox + mn[0]), int(oy + mn[1]), int(oz + mn[2]), int(ox + mx[0]), int(oy + mx[1]), int(oz + mx[2]))
        lods.append(lod)
        extra.append((floors, top, aabb))
        rx0, rx1 = voxio.floordiv(aabb[0], voxio.REGION_VOX), voxio.floordiv(aabb[3] - 1, voxio.REGION_VOX)
        rz0, rz1 = voxio.floordiv(aabb[2], voxio.REGION_VOX), voxio.floordiv(aabb[5] - 1, voxio.REGION_VOX)
        for rx in range(rx0, rx1 + 1):
            for rz in range(rz0, rz1 + 1):
                regions.setdefault((rx, rz), []).append(i)
    log(f"      {total_ops / 1e6:.2f} M box ops, {len(regions)} regions, {time.time() - t:.1f} s")

    log("[5/7] props: templates + placement")
    t = time.time()
    templates, names = PR.build_templates(args.seed)
    placer = PR.Placer(lay, hm, names, args.seed, area=area)
    ninst, nsc = placer.place_all()
    log(f"      {len(templates)} templates, {ninst} instances, {nsc} scatter decals, {time.time() - t:.1f} s")
    import validate
    errors, _ = validate.validate(lay, hm, placer, templates, log=log)
    if errors and not args.allow_errors:
        log("ABORT: layout validation failed (use --allow-errors to write the world anyway)")
        sys.exit(1)

    log(f"[6/7] voxelizing regions with {args.workers} worker(s)")
    t = time.time()
    jobs = [(rx, rz, regions[(rx, rz)]) for (rz, rx) in sorted((k[1], k[0]) for k in regions)]
    pak = voxio.PakWriter(os.path.join(out, "voxels.pak"))
    tot_chunks = tot_solid = tot_bytes = 0
    done = 0
    last = time.time()
    if args.workers > 1:
        pool = mp.Pool(args.workers, initializer=voxio.worker_init, initargs=(specs,))
        it = pool.imap_unordered(voxio.rasterize_region, jobs, chunksize=4)
    else:
        voxio.worker_init(specs)
        pool = None
        it = map(voxio.rasterize_region, jobs)
    for (rx, rz, blob, st) in it:
        done += 1
        if blob is not None:
            pak.add(rx, rz, blob, st[0], st[1])
            tot_chunks += st[0]
            tot_solid += st[1]
            tot_bytes += st[2]
        if time.time() - last > 5.0 or done == len(jobs):
            el = time.time() - t
            eta = el / done * (len(jobs) - done)
            log(f"      {done}/{len(jobs)} regions  {tot_solid / 1e6:7.1f} M voxels  "
                f"{tot_bytes / 1e6:7.1f} MB  elapsed {el:5.0f} s  eta {eta:5.0f} s")
            last = time.time()
    if pool is not None:
        pool.close()
        pool.join()
    pak.close()
    vox_time = time.time() - t

    log("[7/7] writing terrain, roads, buildings, props, POIs, manifest")
    hm.write(os.path.join(out, "terrain.bin"))
    voxio.write_roads(os.path.join(out, "roads.bin"), lay)
    voxio.write_buildings(os.path.join(out, "buildings.bin"), specs, lods, extra)
    voxio.write_props(os.path.join(out, "props.bin"), templates, placer.inst)
    voxio.write_scatter(os.path.join(out, "scatter.bin"), placer.scatter)
    voxio.write_pois(os.path.join(out, "poi.bin"), lay.pois, lay.mission_sites)

    kinds = {}
    for b in specs:
        kinds[b.kind] = kinds.get(b.kind, 0) + 1
    files = {fn: os.path.getsize(os.path.join(out, fn)) for fn in sorted(os.listdir(out))
             if fn.endswith((".bin", ".pak"))}
    info = {
        "generator": GENERATOR_VERSION, "seed": args.seed, "density": args.density, "area": area,
        "voxel_size_m": voxio.VOXEL, "chunk_voxels": voxio.CHUNK, "region_chunks": voxio.REGION_CHUNKS,
        "sea_level": T.SEA_LEVEL, "buildings": len(specs), "building_kinds": kinds,
        "regions": len(pak.index), "chunks": tot_chunks, "solid_voxels": tot_solid,
        "prop_templates": len(templates), "prop_instances": ninst, "scatter": nsc,
        "roads": len(lay.roads), "intersections": len(lay.intersections), "pois": len(lay.pois),
        "mission_sites": len(lay.mission_sites), "files_bytes": files,
        "voxelize_seconds": round(vox_time, 1), "total_seconds": round(time.time() - t_start, 1),
    }
    with open(os.path.join(out, "world_info.json"), "w") as f:
        json.dump(info, f, indent=2)
    import struct
    with open(os.path.join(out, "world.manifest"), "wb") as f:
        f.write(b"ACWM")
        f.write(struct.pack("<IIfIIfIIIQQII", 1, args.seed, voxio.VOXEL, voxio.CHUNK, voxio.REGION_CHUNKS,
                            T.SEA_LEVEL, len(specs), len(pak.index), tot_chunks, tot_solid, 0,
                            len(templates), ninst))
        f.write(GENERATOR_VERSION.encode("ascii").ljust(32, b"\0"))

    if args.previews:
        import preview as PV
        pdir = os.path.join(out, "previews")
        os.makedirs(pdir, exist_ok=True)
        PV.write_png(os.path.join(pdir, "map.png"), PV.map_render(hm, lay, 2048))
        shown = set()
        for b in specs:
            if b.kind in shown or b.kind == "bridge":
                continue
            shown.add(b.kind)
            ops, _, _, _ = B.build(b)
            arr, _ = PV.raster_ops(ops)
            PV.write_png(os.path.join(pdir, f"{b.kind}.png"), PV.iso_render(arr, 3 if arr.shape[0] < 200 else 1))

    log(f"done in {time.time() - t_start:.0f} s: {len(specs)} structures, {tot_solid / 1e6:.0f} M solid voxels, "
        f"{sum(files.values()) / 1e6:.0f} MB in {out}")


if __name__ == "__main__":
    mp.freeze_support()
    main()
