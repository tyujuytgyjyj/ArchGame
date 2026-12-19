# ArchGame world format (citygen 2.0)

The city generator (`tools/citygen/citygen.py`) writes one folder. The engine
loads it with `src/world/WorldData.{h,cpp}`. `tools/worldcheck` verifies it.

```
world/
  world.manifest   global counts + generator version
  world_info.json  human-readable summary (sizes, counts, timings)
  materials.bin    20 physical materials + 256-entry palette
  terrain.bin      4097 x 4097 heightmap (2 m) + surface classes   (zlib)
  roads.bin        road centrelines, intersections, airbase pads
  buildings.bin    10.5k building records + LOD boxes
  voxels.pak       all building/bridge/pier voxels, 64 m regions   (zlib)
  props.bin        50 voxel prop templates + ~125k placed instances
  scatter.bin      ~250k decorative decals (shells, seaweed, flowers, rocks)
  poi.bin          named points (spawn, runway, HQ, pad...) + mission sites
  previews/        optional PNGs (--previews)
```

All numbers are little-endian. Strings are fixed-size, NUL-padded ASCII.
Every file starts with a 4-byte magic and a `u32` version.

## Coordinates and the voxel grid

* Engine coordinates: **x = east, y = up, z = south**, metres. Sea level is y = 0.
  (The old Blender script used y = north, z = up; engine z = -blender y.)
* Voxel size **0.25 m**. World voxel `(ix, iy, iz)` covers
  `[ix*0.25, (ix+1)*0.25) x [iy*0.25, ...) x [iz*0.25, ...)`. Coordinates are signed.
* **Chunk** = 32 x 32 x 32 voxels (8 m). Chunk `(cx, cy, cz)` holds voxels
  `ix in [cx*32, cx*32+32)` etc. Inside a chunk the linear index is
  `x + 32*(z + 32*y)` (x fastest, then z, then y).
* **Region** = 8 x 8 chunk columns (64 m x 64 m), all heights. Region `(rx, rz)`
  holds chunks with `floor(cx/8) == rx` and `floor(cz/8) == rz`.
* A voxel value is a **palette index** (u8). 0 = air.

## materials.bin  (`ACMT`, v1)

```
char[4] "ACMT"; u32 version=1; u32 materialCount (20); u32 paletteCount (256)
materialCount x 44 bytes:
  u8 id; char[23] name; f32 density; f32 hardness; f32 strength; f32 flammability;
  u8 soundClass; u8 debris; u8[2] pad
256 x 30 bytes (palette):
  u8 material; u8 r, g, b; u8 emissive; u8 roughness; u8 flags; char[23] name
```

Material ids: 0 air, 1 concrete, 2 reinforced_concrete (rebar), 3 brick,
4 glass, 5 steel, 6 wood, 7 plaster, 8 stone, 9 roof_tile, 10 metal_sheet,
11 asphalt, 12 foliage, 13 rubber_plastic, 14 foundation, 15 light, 16 soil,
17 fabric, 18 water_decor, 19 tile.

* `density` is an **effective** density (kg/m3) for a 25 cm voxel. A glass voxel
  stands for a ~1 cm pane (100 kg/m3), a metal-sheet voxel for ~2 mm cladding
  (160 kg/m3), a steel voxel for a beam section (3900 kg/m3). Voxel mass =
  `density * 0.25^3`.
* `hardness` (0..1) = resistance to blasts/impacts. `strength` (0..1) = load-bearing
  capacity for structural checks. `flammability` (0..1) drives fire spread.
* `soundClass`: 0 concrete, 1 brick, 2 glass, 3 metal, 4 wood, 5 soft.
* `debris`: 0 dust, 1 chunks, 2 shatter, 3 splinter, 4 bend, 5 leaves.
* **foundation** voxels are the static anchors: any voxel group connected to a
  foundation voxel is supported; groups that lose that connection must fall.
* Palette `flags`: 1 translucent, 2 emissive only at night (window lights, lamps),
  4 always emissive (signs, beacons, screens), 8 water-like.
* Per-voxel colour noise (brick courses, concrete grain) is applied in the shader
  from the world voxel position, so the palette only stores base shades.

## terrain.bin  (`ACTR`, v2)

```
char[4] "ACTR"; u32 version=2; u32 n (4097); f32 spacing (2.0);
f32 originX (-4096); f32 originZ (-4096); f32 heightScale (0.01); f32 heightOffset (-64);
u32 compression (1 = zlib); u32 heightBytes; u32 surfaceBytes; f32 seaLevel (0)
zlib(u16 heights[n*n])     height(m) = h * heightScale + heightOffset, index z*n + x
zlib(u8 surface[n*n])
```

Sample `(i, j)` is at `x = originX + i*spacing`, `z = originZ + j*spacing`.
Surface classes: 0 grass, 1 sand, 2 rock, 3 dirt, 4 forest, 5 asphalt,
6 sidewalk, 7 seabed, 8 riverbed, 9 park, 10 plaza, 11 runway, 12 beach scrub.

Road corridors and intersections are already flattened into the heightmap, so
**road surfaces should be draped on the terrain** (except on bridge points, see
below). Wet sand is not stored: the renderer derives it from height vs. the
animated waterline.

## roads.bin  (`ACRD`, v1)

```
char[4] "ACRD"; u32 version; u32 roadCount; u32 pointCount; u32 intersectionCount; u32 padCount
roadCount x 24:  u32 id; u8 kind; u8 axis; u16 pad; f32 width; f32 sidewalk; u32 firstPoint; u32 pointCount
pointCount x 16: f32 x, y, z; u32 flags        (bit0 = point lies on a voxel bridge deck)
intersectionCount x 28: f32 x, y, z, sizeX, sizeZ; u32 roadA; u32 roadB
padCount x 24:   u8 kind; u8[3] pad; f32 x0, z0, x1, z1, y   (kind 0 apron, 1 helipad, 2 runway shoulder, 3 plaza)
```

* Kinds: 0 highway (26 m), 1 arterial (22 m), 2 avenue (16 m), 3 local (10 m),
  4 runway (48 m), 5 taxiway (22 m). `sidewalk` is the width of each sidewalk.
* `axis` 0: the road runs along x at constant z; 1: along z at constant x.
  Points are every 4 m along the centreline.
* Sidewalks are drawn 0.15 m above the carriageway (props on sidewalks sit there).
* **Bridges:** points flagged as bridge sit exactly on the voxel deck surface.
  The engine must not draw the road mesh there; the voxel bridge is the road. The
  deck follows the profile in 4 m steps (25 cm voxel steps on sloped viaducts), so
  vehicle physics should use the smooth point profile as the driving surface
  while the deck below it is intact.
* Max grade 22% (hill roads), max height step between points 0.9 m.

## buildings.bin  (`ACBL`, v1)

```
char[4] "ACBL"; u32 version; u32 buildingCount; u32 lodBoxCount
buildingCount x 80:
  u32 id; u8 kind; u8 zone; u8 front; u8 floors
  i32 origin[3]                 world voxel coords of the building's local origin
  i32 aabbMin[3]; i32 aabbMax[3]  world voxel bounds (max exclusive) of all its voxels
  f32 x0, z0, x1, z1            footprint (m)
  f32 baseY; f32 foundY; f32 topY  ground-floor level, foundation bottom, highest voxel (m)
  u32 lodFirst; u16 lodCount; u16 flags
lodBoxCount x 28:
  f32 min[3]; f32 max[3]; u8 palette; u8 glassPct; u16 buildingIdLow16
```

* Kinds: 0 tower, 1 office, 2 apartment, 3 house, 4 shop, 5 warehouse, 6 hangar,
  7 atc_tower, 8 hq, 9 fuel_tank, 10 icbm_pad, 11 pier, 12 bridge.
* Zones: 0 downtown, 1 urban, 2 coastal, 3 industrial, 4 suburb, 5 park, 6 airbase.
* `front`: side facing the street (0 -z, 1 +z, 2 -x, 3 +x).
* LOD boxes are the building's massing (1-4 boxes) for far rendering: draw them
  with the palette colour and a procedural window grid covering `glassPct` %.

### What buildings contain (for destruction)

Every building is a real structure, not a shell:

* Foundation: perimeter footing + a pad under every column, down to 1.5 m below
  the lowest ground under the footprint. The bottom two layers are FOUNDATION.
* Columns (reinforced concrete 0.5 x 0.5 m, steel in warehouses/hangars) on a
  6-8 m grid, running floor to roof.
* Reinforced floor slabs (25 cm) on every storey.
* Exterior walls by style: glass curtain wall with steel mullions and spandrels
  (towers), concrete/stone with ribbon windows and pilasters (offices), brick or
  plaster with punched windows, sills and balconies (apartments), pastel stucco
  or wood with gable/hip roofs (houses), storefronts with awnings and neon (shops),
  metal cladding with roll-up doors and loading docks (warehouses).
* Interiors: reinforced stair/elevator core with switchback stairs on every
  floor, plaster partitions with door openings, apartment corridors with doors.
* Roofs: parapets, mechanical penthouse, AC units, water tanks on legs, antennas
  with beacons, solar panels, roof gardens, rooftop pools, billboards, helipads,
  spires, glass crowns.
* Window glass is 1 voxel; ~1/3 of windows use a lit-at-night palette entry.

## voxels.pak  (`ACVP`, v2)

```
header (40 bytes):
  char[4] "ACVP"; u32 version=2; f32 voxelSize; u32 chunkDim (32); u32 regionChunks (8);
  u32 regionCount; u64 indexOffset; u32 compression (1 = zlib); u8[4] pad
region blobs ...
index at indexOffset, regionCount x 32 bytes, sorted by (rz, rx):
  i32 rx; i32 rz; u64 offset; u32 compressedSize; u32 rawSize; u32 chunkCount; u32 solidVoxels
```

Each region blob is a zlib stream. Inflated, it is:

```
char[4] "RGN1"; i32 rx; i32 rz; u32 chunkCount; u32 solidVoxels; u64 checksum
chunkCount x 20: i16 cx, cy, cz; u16 flags; u32 dataOffset; u32 dataSize; u32 solid
chunk data ... (dataOffset is from the start of the inflated blob)
```

* `flags` bit0 = uniform chunk: data is 1 byte, every voxel has that value.
* Otherwise data is RLE runs of 3 bytes: `u8 value; u16 runLength` (1..65535),
  covering exactly 32768 voxels in chunk index order.
* Only chunks with at least one solid voxel are stored.
* Checksum (lets the engine detect corruption, and proves Python and C++ agree):
  `chunkHash = sum_i v[i] * ((i*2654435761 + 97531) mod 2^32)` (u64 wrapping),
  `key = (cx*73856093) ^ (cy*19349663) ^ (cz*83492791)` (64-bit two's complement),
  `regionChecksum = sum over chunks (chunkHash ^ key)` (u64 wrapping).

Typical full city: ~5,900 regions, ~575k chunks, ~1.33 billion solid voxels,
53 MB compressed (1.9 GB as RLE, 19 GB as raw voxels). Decoding runs at
~550 M voxels/s per 2 cores; the slowest (downtown) region takes ~50-75 ms,
so streaming must decode on worker threads.

## props.bin  (`ACPR`, v1)

```
char[4] "ACPR"; u32 version; u32 templateCount; u32 instanceCount
per template: char[32] name; f32 voxelSize; u16 sx, sy, sz; u16 flags; f32 pivotX, pivotZ;
              u32 solidVoxels; u32 rleBytes; u8 rle[rleBytes]   (same RLE, [y][z][x] order)
instanceCount x 24: u16 templateId; u16 flags; f32 x, y, z; f32 yaw; u32 seed
```

* Templates have their own voxel size: 0.125 m for vehicles and street furniture,
  0.25 m for trees, containers, boats, lifeguard towers.
* Instance position = where the template's `(pivotX, 0, pivotZ)` voxel point goes.
  Yaw rotates about +y: template +x maps to world `(cos yaw, 0, -sin yaw)`.
  Vehicles face +x. Traffic drives on the right.
* Instance flags: 1 static (anchored until hit), 2 dynamic (free rigid body),
  4 traffic (in a driving lane), 8 floating (boats), 16 parked.
* Templates: 8 sedans, 4 SUVs, 2 vans, 2 pickups, police car, taxi, bus,
  5 shipping containers, 2 yachts, street lamp, traffic light, bench, bin,
  hydrant, bus stop, 4 beach umbrellas, lounger, lifeguard tower, jersey barrier,
  3 palms, 3 broadleaf trees, 3 pines, 2 bushes.

## scatter.bin  (`ACSC`, v1)

```
char[4] "ACSC"; u32 version; u32 count
count x 24: u8 type; u8[3] pad; f32 x, y, z, yaw, scale
```
Types: 0 shell, 1 seaweed, 2 pebble, 3 driftwood, 4 flowers, 5 grass tuft, 6 rock.
These are render-only decals/meshes (too small for 25 cm voxels).

## poi.bin  (`ACPO`, v1)

```
char[4] "ACPO"; u32 version; u32 poiCount; u32 siteCount
poiCount x 48: char[32] name; f32 x, y, z, yaw     (y = ground level)
siteCount x 20: u8 zone; u8[3] pad; u32 buildingId; f32 x, y, z
```
POI names: `spawn_player`, `hq_terminal`, `hq_building`, `runway_start`,
`runway_end`, `b52_parking`, `humvee_spawn`, `icbm_pad`, `helipad`,
`marina_pier` (x3), `vehicle_spawn` (x~8), `downtown_center`, `beach`,
`central_park`. Mission sites are candidate target buildings per zone.

## world.manifest  (`ACWM`, v1)

```
char[4] "ACWM"; u32 version; u32 seed; f32 voxelSize; u32 chunkDim; u32 regionChunks;
f32 seaLevel; u32 buildings; u32 regions; u32 chunks; u64 solidVoxels; u64 reserved;
u32 propTemplates; u32 propInstances; char[32] generator
```
`loadWorld` checks that these counts match the other files.
