# Performance budget

Method: every room of real generated buildings (all floors, 6 seeds per type) was furnished by the reference furnisher at four densities. Numbers are per building; the city numbers multiply by an **assumed** mix of 10,500 buildings (the generator does not publish exact counts): apartment 34.0%, house 20.0%, shop 22.0%, office 10.0%, tower 2.0%, warehouse 8.0%, hangar 1.0%, hq 1.5%, atc_tower 1.5%.
The sample buildings use the generator's larger footprints, so the real averages are probably lower.

## Per building (density 1.0 / 0.25)

| type | floors | rooms | items | voxels | est. rigid pieces | dynamic props | furnished m2 | voxels / m2 |
|---|---|---|---|---|---|---|---|---|
| apartment | 6 | 88 | 1144 / 919 | 148,625 / 124,727 | 8,684 / 7,058 | 141 / 87 | 2034 | 73 |
| house | 3 | 5 | 86 / 66 | 10,672 / 8,032 | 796 / 594 | 9 / 6 | 248 | 43 |
| shop | 3 | 18 | 505 / 348 | 165,780 / 107,614 | 9,732 / 6,508 | 90 / 46 | 1093 | 152 |
| office | 5 | 37 | 1303 / 932 | 120,075 / 83,480 | 8,606 / 6,006 | 445 / 284 | 3198 | 38 |
| tower | 11 | 89 | 4027 / 3217 | 359,690 / 287,553 | 26,379 / 21,216 | 1372 / 1028 | 9791 | 37 |
| warehouse | 1 | 5 | 205 / 121 | 173,109 / 94,228 | 23,249 / 12,743 | 56 / 28 | 1666 | 104 |
| hangar | 1 | 1 | 60 / 46 | 6,836 / 3,673 | 378 / 240 | 10 / 5 | 2835 | 2 |
| hq | 3 | 11 | 260 / 231 | 42,072 / 32,466 | 2,740 / 2,280 | 71 / 68 | 1024 | 41 |
| atc_tower | 2 | 3 | 155 / 120 | 21,785 / 14,120 | 1,437 / 1,022 | 44 / 30 | 569 | 38 |

## Whole city, every room furnished

| density | items (placements) | voxels | est. rigid pieces if all destroyed | dynamic-flag props | modelled mass (t) | instance data (MB) |
|---|---|---|---|---|---|---|
| 1.0 | 7,888,632 | 1,293,755,295 | 89,956,142 | 1,550,588 | 339,988 | 189 |
| 0.5 | 6,821,622 | 1,105,530,352 | 75,612,145 | 1,267,411 | 286,692 | 164 |
| 0.25 | 6,036,179 | 945,646,345 | 63,490,858 | 982,590 | 240,662 | 145 |
| 0.0 | 4,899,212 | 741,857,174 | 45,457,090 | 622,388 | 175,979 | 118 |

## Disk

- Template library: `furniture_ext.props.bin` 238 KB, `furniture_base.props.bin` 237 KB (666 RLE templates, shared by every instance); the editable .vox files add 1.3 MB (not needed at runtime).
- Placements: one props.bin instance record is 24 bytes -> 189 MB for the whole city at density 1.0 (145 MB at 0.25). Furniture is instanced from templates, so the voxel totals above are runtime/GPU numbers, not disk numbers; if the engine ever baked furniture into world chunks, 1 voxel ~ 1 byte before compression.

## Why the engine must limit it

Everything furnished at once would be about 1.2 billion voxels and tens of millions of potential rigid pieces. Density alone does not fix that (essentials such as racks, desks and beds dominate), so the limits below are what matter:

1. **Streaming radius**: furnish a building only when it is inside the loaded region and within ~60-80 m of the player (or when its interior becomes visible/entered). A 60-building neighbourhood costs roughly 6 M voxels and ~35k placements, not 1.2 G.
2. **Lazy per floor**: generate the floor the player is on and +-1 floor; average cost per floor is ~20-35 k voxels. Seed = hash(building id, floor) so the result is deterministic and can be regenerated or discarded without saving anything.
3. **Density slider by distance**: 1.0 inside 40 m, 0.5 to 80 m, 0.25 to 120 m, 0 beyond (essentials only); also a global slider for weak GPUs. Skip `rug_*`, `plant_small`, `smoke_detector`, wall pictures first (flagged small/decor in the catalog).
4. **Static until hit**: instance flag 1 (anchored) for everything heavy; only the ~10 % flagged dynamic (boxes, chairs, small items) start as free bodies.
5. **Per-building caps**: e.g. <= 150 k voxels and <= 60 dynamic bodies per building; the warehouse rack rows are the only content that can exceed this (`density` scales their bay count).
6. **Piece budget**: the engine's own rigid-body cap applies after destruction; the catalog's `est_fragments` lets it reserve pieces per asset (median asset ~ 8, large racks/forklift 20-60).

Python generation cost (reference implementation, not optimised): about 0.4 s per building on average (a C++ port of the same rules should be orders of magnitude faster).
