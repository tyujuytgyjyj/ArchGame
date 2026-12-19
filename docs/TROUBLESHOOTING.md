# Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Game starts but the city is missing / `world` not found | generate it: `python3 tools/citygen/citygen.py --out world`, or pass the folder: `archgame.exe D:\path\to\world` |
| `modelpak: data/models.pak not found` in `archgame.log` | the external `data/` pack is absent; the game uses procedural meshes (`docs/ASSETS.md`) |
| No menu music | the music pack is absent (not shipped); interface sounds still work (`docs/AUDIO.md`) |
| Official build does not show the Destruction Lab | by design; use `archgame_dev` (`docs/EDITIONS_AND_DEV_CONTENT.md`) |
| `development-only map '<id>' not registered` in the log | a `dev_only` map was found outside the dev content root or in an official build - expected |
| Shader compile warnings at first start | HLSL is compiled by the system `d3dcompiler_47.dll` and cached in `shadercache\`; delete the cache after a GPU driver change |
| Very low frame rate on a weak PC | Video > Preset Low, Resolution Scale 67 %, lower Render Distance; Options > Destruction > Debris limit |
| A collapse looks different each run | by design (wall-clock budgets keep slow PCs responsive); tests use deterministic mode |
| `uipreview` PNGs show no 3D scene | they are software rasterizations of the UI layer only (`docs/UI_UX.md`) |
| Headless tests fail with `maps/... not found` | run them from the repository root (or a directory with `maps`, `dev_maps`, `data` symlinks) |
