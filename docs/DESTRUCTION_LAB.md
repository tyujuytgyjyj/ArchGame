# ArchGame Structural Destruction Laboratory (development build only)

`dev_maps/destruction_lab/` - a test range for the destruction systems. It exists **only in the development
edition**: it is generated into `dev_maps/` (never `maps/`), marked `"dev_only": true`, registered only by
`archgame_dev`, and excluded from release packages (`docs/EDITIONS_AND_DEV_CONTENT.md`).

Open it from the development main menu (**Destruction Lab** tile) or Maps > the card tagged DEV ONLY.
Spawn is at (0, 4, 70) m looking toward the tower; use Sandbox tools (explosives, rocket, wrecking ball ...)
and Options > Debug (structure view: elements coloured by load utilisation) / SICD pages.

## Layout (2 km x 2 km, flat terrain at y = 4 m)

| Zone | Centre (x, z) m | Contents |
|---|---|---|
| Tower | (0, 0) | 20-storey reinforced-concrete tower, 36 x 28 m plan, 79.8 m high |
| A - materials | (-240, 0) | 12 identical sample panels, one per material |
| B - structural | (-240, 200) | columns, beams, portal frames, slabs on columns, RC and steel bridges, cantilever slabs |
| C - explosions | (240, 0) | brick houses, bunkers, glass pavilions and steel sheds on rings around a blast pad (about 15 / 30 / 60 m) |
| D - impact | (240, -200) | target walls of graded thickness, a column row for ramming, a long run-up lane |
| E - progressive collapse | (-240, -200) | 3-, 6- and 10-storey frames, a transfer-beam frame, a bearing-wall block |
| F - debris | (0, -260) | rubble sources, an empty catch pad, stacked 1 m blocks, a silo (settling / sleeping / wake-up tests) |

The tower: 20 storeys of 3.25 m (26 voxels), 1 m columns on a 6 x 7 m grid, a reinforced-concrete core with
stairs and a service shaft, slabs every storey, a glass curtain wall. Total 62 structures, 11.05 M solid voxels,
0.27 MB on disk (`validate`: 0 errors).

## Regenerating

```
python3 tools/mapgen/destruction_lab.py --out dev_maps/destruction_lab     # seed 4242, ~1 s
build/worldcheck dev_maps/destruction_lab                                  # RESULT: OK
```

## Voxel size

The lab is authored at 12.5 cm like every other map (not 10 cm). The generator places geometry in voxel
units (e.g. `FH = 26` voxels per storey, 8-voxel columns); a 10 cm version needs 32-voxel storeys and
re-derived coordinates throughout and was not attempted. The engine can load 10 cm worlds
(`world::gVoxelSize`), so this is an authoring limitation, not an engine one.

## Acceptance tests

`build/labtest dev_maps/destruction_lab [n]` runs the physics tests P0-P10 against this map
(`docs/TESTING.md` lists each and its criteria). `labtest <map> 96` prints a per-storey voxel census and the
heaviest bodies every 3 s of a storey-cut collapse (diagnostic); `97` / `98` dump plan and column views.
