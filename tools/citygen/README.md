# citygen: the city generator

Replaces `build_mega_city_8km_293.py`. Runs with plain Python (3.9+) and numpy.
Blender is no longer needed.

```bat
pip install numpy
python tools\citygen\citygen.py --out world --previews
```

| option | meaning |
|---|---|
| `--out DIR` | output folder (default `<repo>/world`) |
| `--seed N` | city seed (default 2026, the original world) |
| `--density 0.2..1.0` | fewer towers and houses when lower (1.0 = ~10.5k structures) |
| `--workers N` | voxelizer processes (default: CPU cores - 1) |
| `--area=x0,z0,x1,z1` | only generate this rectangle (quick tests); note the `=` |
| `--previews` | write `previews/map.png` and one isometric PNG per building type |
| `--allow-errors` | write the world even if layout validation fails |

Full city on a 2-core machine: about 95 s, with about 0.5 GB of RAM per process (the main process plus each worker). On a 6-8 core
desktop expect roughly 30-40 s. Output is about 81 MB.

## Pipeline

1. `materials.py` - 20 physical materials, 208 palette colours (materials.bin)
2. `terrain.py` - analytic terrain (hills, river, coast, dunes, flat airbase),
   baked to a 4097^2 heightmap with surface classes
3. `layout.py` - road grid (highway, arterials, avenues, local streets), river
   bridges (rim-to-rim viaducts in the hills), blocks, lots, zones, building
   assignment, airbase, ICBM pad, marina piers, points of interest
4. `buildings.py` - 13 archetypes as ordered voxel box operations
5. `props.py` - 50 prop templates and ~125k placed instances, ~250k scatter decals
6. `validate.py` - automated checks: no overlaps, no road clipping, no floating or
   buried foundations, drivable grades, props resting on surfaces, POIs clear
7. `voxio.py` - parallel region rasterizer, RLE + zlib, binary writers

Format specification: `docs/WORLD_FORMAT.md`. Verify any output with
`worldcheck <world_dir>` (see the top-level README).

`preview.py` renders isometric views, cut-away sections and a city map with no
extra packages; use it when changing an archetype.
