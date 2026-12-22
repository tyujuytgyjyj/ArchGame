# Official and Development editions

One source tree, two executables, one engine library.

```
engine (static library)      <- all gameplay, physics, audio, UI code. Identical in both editions.
archgame      = engine + Win32/D3D11 front end
archgame_dev  = engine + Win32/D3D11 front end + -DSINK_DEV_EDITION=1
```

`SINK_DEV_EDITION` is defined **on the executable target only** (`CMakeLists.txt`), and its single use is
in `src/platform/Win32Main.cpp`: `game.setDevContentRoot("dev_maps");` before `game.start()`. Everything
else asks the running object: `Game::devEdition()` is `!devMapsRoot_.empty()`.

## What differs

| | Official | Development |
|---|---|---|
| `dev_maps/` scanned | promoted official maps only (`djen_djen_port`) | yes |
| Maps tagged `"dev_only": true` | refused with a warning (except promoted `djen_djen_port`) | registered (sorted last, tagged DEV ONLY) |
| Main menu | Play, Sandbox, Maps, Tutorial; Options, Exit | + Destruction Lab tile, Dev tools pill, "Development build" chip |
| Options tabs | Video, Audio, Controls, Gameplay, Effects, Destruction | + Debug, full SICD (replaces Destruction) |
| Package contents | no `dev_maps/`, no lab files | `dev_maps/destruction_lab/` included |

The F3 performance telemetry overlay and the F5 structure view remain available in both editions (they are
player-facing diagnostics, documented in `HISTORY.md`); only the *options pages* for debug and SICD tuning are
dev-only.

## Why hiding the button is not the mechanism

Four independent layers keep the lab out of the official edition:

1. **Registration** (`MapCatalog::scan`): a `dev_only` map is registered only when `devMapsRoot` is non-empty
   **and** the map comes from that root. Exception: `djen_djen_port` (`Djen Djen Port`) is promoted into the
   official catalog from either `maps/` or `dev_maps/`. Any other `dev_only` map found outside the dev root
   is refused with `development-only map '<id>' not registered (not a development build)`. An unflagged map
   inside the dev root (other than `djen_djen_port`) is refused too.
2. **Direct load** (`Game::start`): a `world/map.json` marked `dev_only` (except `djen_djen_port`) in a
   non-dev build is rejected *before* the catalog scan and the world directory resets to `world`.
3. **Build config**: the dev root is a compile-time opt-in on `archgame_dev` only.
4. **Packaging** (`tools/package/package_build.py`): builds each package from an allow-list, then *verifies*
   the official tree contains no `dev_maps/`, no file named like the lab, no `map.json` with `dev_only`, and
   (for a Windows build) no `dev_maps` string in the official executable.

## How it is tested

`build/devgatetest` builds a synthetic map tree and drives the real `Game` as official and as dev: the dev
map must be listed only in dev, must be refused (with the dev-gate warning, not a parse error) everywhere else,
including as the start world, and an unflagged map in the dev root must be refused. 18 checks.

## Adding another development-only map

1. Put it under `dev_maps/<id>/` with `"dev_only": true` in `map.json`.
2. Nothing else: the scanner, the menu tile logic (first dev-only map found) and the packager's exclusion
   rule already cover it.
