# Runtime assets (`data/`)

The repository contains code, the generated-or-committed maps (`maps/`, `dev_maps/`), generators and tools.
It does **not** contain the binary runtime packs, which are produced by tools in `tools/` from source assets
the repository does not hold. The game expects them in `data/` next to the executable:

| Path | Produced by | If missing |
|---|---|---|
| `data/textures.pak` | `tools/texturepack` | flat palette colours (Material Detail off), `texturetest` cannot pass |
| `data/models.pak` | `tools/assetpack` (`pack_models.bat`) | procedural fallback meshes (logged: `modelpak: data/models.pak not found`) |
| `data/aircraft/*` | flight data packs | flight tests cannot run, aircraft unavailable |
| `data/furniture/*`, `docs/furniture_pack` | `tools/furniturepack` | interiors without furniture, `phase9test` furniture section cannot run |
| `data/effects/{fire,smoke,dust,water}/*.pak` | `tools/vfxpack` | procedural particle fallback |
| `data/audio/*` (MBSIN3 encrypted packs, menu music) | `tools/pack_*_mbsin3.py` | procedural sound effects; **no menu music** |
| `data/aero/aircraft/f16/f16.xml` + `sink_aero.dll` | JSBSim data | realistic flight modes unavailable |

None of these were available when this overhaul was done, so a delivery assembled from this repository alone
runs with fallbacks (placeholder meshes, no music, no aircraft). To get the complete experience copy your `data/`
folder next to `archgame.exe` / `archgame_dev.exe`.

No third-party music was added. Putting music into the pack is the project owner's decision (licensing);
`docs/AUDIO.md` describes how the music bus behaves when it is present.
