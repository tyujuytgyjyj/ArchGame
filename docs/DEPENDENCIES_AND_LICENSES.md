# Dependencies and licenses

Compiled from the license files and headers present in this repository. **Not legal advice**; items under
"Open questions" need a human decision before redistribution.

| Component | Where | Use | License (as found) |
|---|---|---|---|
| Jolt Physics | `third_party/JoltPhysics` | rigid-body dynamics | MIT (Copyright 2021 Jorrit Rouwe) - `third_party/JoltPhysics/LICENSE` |
| vox3D | `src/destruction/vox3d`, `third_party/vox3d` | voxel section-stress fracture (`fracture.c`) | MIT (Copyright 2026 Tribulla) - `LICENSE` in both copies |
| miniaudio v0.11.26 | `third_party/miniaudio` | audio device backend | public domain or MIT-0 (choice), stated at the top of the header |
| miniz | `third_party/miniz` | zlib inflate for embedded atlases / logo | MIT (RAD Game Tools, Valve, Rich Geldreich) - `third_party/miniz/LICENSE` |
| karhu terrain-erosion (shallow water) | `src/water/karhu_fluid`, `third_party/karhu_fluid` | water solver | test header calls it "MIT"; **no license file is present in the tree** - see Open questions |
| JSBSim + GeographicLib + simgear pieces | `src/aero/core` | optional flight-dynamics DLL (`sink_aero.dll`) | JSBSim LGPL-2.1 (`src/aero/core/COPYING`); GeographicLib MIT; other bundled licenses in their folders |
| D3D12 headers | `third_party/d3d12_headers` | optional ray-tracing DLL build | MIT (header notice: Copyright (c) Microsoft Corporation, "Licensed under the MIT license") |
| font8x8 | `third_party/font8x8_basic.h` | legacy debug glyphs | public domain |
| Anonymous Pro Bold | `src/ui/UiFont.h` (baked atlas) | legacy pixel UI font | SIL Open Font License 1.1 (texts in `third_party/fonts/`) |
| Inter | `src/ui/OobeFont.h` (baked atlases, Regular and Bold) | all UI text | SIL Open Font License 1.1 (Copyright 2016 The Inter Project Authors). The tool that baked the atlas is not in the repository |
| Lua 5.1.5 (phase 3) | `third_party/lua51` | sandboxed gameplay scripts (`scripts/*.lua`, embedded at build time) | MIT (Copyright 1994-2012 Lua.org, PUC-Rio) - `third_party/lua51/COPYRIGHT`. Unmodified sources taken from the `lupa` 2.9 source package on PyPI (sha256 checked against PyPI), because lua.org was not reachable from the build machine - `third_party/lua51/ORIGIN.txt`. `lua.c`, `luac.c`, `print.c` left out |
| Windows system libraries | link: `d3d11`, `dxgi`, `winmm`, `mfplat`, `mfreadwrite`, `mfuuid`, `ole32` | | provided by the OS / SDK |
| Build-time only | CMake, Ninja, zig (cross-compile check), Python + numpy / Pillow (generators); phase 3: glslang-tools and spirv-tools from Ubuntu's archive (offline HLSL check, `tools/shadercheck`), matplotlib (test plots) | | not redistributed |

## Phase 2 record (volumetric smoke, structural model, evidence tools)

* No new third-party library, source file, shader, texture or model was added. `VolumeSmoke`, the structural
  additions, the compute shader `kVolSmoke`, the CPU preview renderer and the lab scenes were written for this
  engine. The numerical methods used (staggered-grid semi-Lagrangian / flux advection, Gauss-Seidel pressure
  projection, buoyancy, vorticity confinement) are textbook techniques; no code was taken from any implementation.
* Reference material (read, not copied): the Teardown mod "Structural Integrity & Collateral Damage System"
  (Steam Workshop 2598660254; only its changelog, discussions and a mirror's description were reachable),
  Teardown (Tuxedo Labs) via public technical write-ups (acko.net, juandiegomontoya.github.io, 80.lv). Their
  *observable behaviour* was the target; no mod file, script, source, shader, model, texture or sound was obtained.
  See `docs/REFERENCE_COMPARISON.md`.
* `karhu_fluid` still has no license file in the tree (open question 1 below); the smoke solver does not use it.

## What was **not** done

* No proprietary Teardown mod files, source or assets were obtained, copied or reverse-engineered. The SICD
  settings and behaviour in the existing code predate this overhaul, and the blast-pressure ray model added
  here is original work written for this engine.
* No BeamNG.drive assets were used; only the publicly visible organisation of its menu was a reference.
* No copyrighted music was added; menu music remains an external, unshipped pack.
* No new third-party library was added by this overhaul.

## Open questions (need the project owner)

1. **karhu_fluid**: the upstream project is public but this tree has no license file; confirm its license before shipping.
2. **JSBSim (LGPL-2.1)** is built as a separate DLL (`sink_aero.dll`), which is the arrangement LGPL expects; the
   distribution must then include the LGPL text, the JSBSim source offer, and keep the DLL replaceable.
3. **Inter / Anonymous Pro**: the official OFL texts (downloaded from the fonts' own GitHub repositories) are now in
   `third_party/fonts/` and `CREDITS.txt` exists; the packaging script copies both into the packages. Still open:
   the baked glyph atlases were produced by tools that are not in the repository, so that they really are the
   unmodified fonts is taken from the source comments and is not independently verified.
4. **d3d12_headers**: keep Microsoft's MIT notice if these headers are redistributed.
5. The external `data/` packs (models, textures, audio, MBSIN3 encrypted audio) have their own provenance; they
   are not covered here because they are not in the repository.

## Phase 3 record

- **Lua 5.1.5** added (above). It is the only new code compiled into the game.
- **Assets:** none added. The elevator, doors and machinery are drawn from the engine's coloured cube instances. Their sounds reuse the existing sound set; no new audio files and no music.
- **References, nothing copied.** The Teardown modding API page was read in phase 3. It separates plain particles (billboards, simulated with gravity and velocity: fire, debris, rain) from smoke particles (simulated with fluid dynamics and rendered with special techniques). The game follows the same split: volumetric fluid smoke and dust, with billboard fire, sparks and chips. The Steam Workshop item 2598660254 was not re-read in phase 3. No code, data or asset of Teardown or of any mod is in the tree.
- **Third-party Wine builds were not used.** Ubuntu's own `wine64` package was used for the Windows smoke test. `d3dcompiler_47.dll` (Microsoft) was not downloaded from any unofficial source; it was requested from the project owner.
