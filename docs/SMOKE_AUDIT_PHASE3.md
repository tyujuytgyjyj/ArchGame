# Smoke audit (phase 3): the old `SmokeField`, what replaced it, and what is and is not verified

The phase-3 order asked for the existing `SmokeField` (64 x 36 x 64 cells, 0.5 m, about 32 x 18 x 32 m) to be inspected before deciding anything, with ten specific questions. The answers come from reading `src/fx/SmokeField.h/.cpp` (unchanged since the original upload; checked against `archgame_orig`), `src/game/Simulation.cpp`, `src/fx/Particles.cpp` and every renderer file.

**Status labels used here:** *Implemented* (code exists), *Compiled* (builds), *Tested* (an automated test of the simulation passes, headless), *Shader-checked* (compiled by an independent HLSL compiler, see below), *Not verified on Windows / a GPU*.

## The ten questions about `SmokeField`

| # | Question | Answer (with the code that shows it) |
|---|---|---|
| 1 | How is density represented? | One dense, collocated grid of 147 456 cells: `dens_`, `temp_`, `soot_` (float, cell centred, plus `next*` copies). A single density channel; soot is a 0..1 colour weight (0 white steam .. 1 black). No separate dust channels, no mass books. |
| 2 | How are velocities updated? | Cell-centred `vx_/vy_/vz_` (not staggered). Forces: buoyancy, wind relaxation in cells open to the sky, vorticity confinement, a push from moving bodies, an extinguisher jet. Projection: central-difference divergence over two cells with an added "expansion" source `dens * (0.55 + 0.95 temp)`, 16 Gauss-Seidel sweeps (the comment says 8), pressure warm-started at 0.6x, gradient subtracted with solid neighbours mirrored. A collocated grid with central differences does not make the field exactly divergence-free and is prone to checkerboard pressure modes. |
| 3 | How is smoke advected? | Semi-Lagrangian back-trace with trilinear sampling for every field (density, temperature, soot, velocity), then exponential decay: density 4.5 %/s, temperature 22 %/s, velocity 35 %/s. Not conservative: mass is neither preserved nor counted. |
| 4 | How does buoyancy work? | `vy += (temp * 4.2 - 0.10) * dt` in cells with density over 0.005 (`step`, "1. Thermal buoyancy"). Cold smoke sinks slowly at a fixed rate; there is no weight of dust. |
| 5 | How does it interact with solid geometry? | A cell is solid if at least a third of its sampled voxels are solid (at 0.125 m voxels: 8 samples on a stride of 2, so two hits make it solid) or it lies under the terrain. Solid cells are zeroed and the pressure solve treats them as walls (Neumann). A one-voxel (0.125 m) partition is caught by only half of the sample planes, so **thin interior walls can leak**. `notifyWorldCarved` exists to re-bake a blown-open region, but **nothing calls it**. |
| 6 | How does the domain move or expand? | It does not. `anchorAround` places the box once, at the first injection (centred in x/z, base at `min(y - 3, ground - 1)`), and it stays there until all its smoke is gone (`active_ = false` when no cell is active). Emissions outside the box in the meantime are **silently dropped** (the clamped index range is empty). |
| 7 | How does the GPU rendering pass work? | **There is none.** `packVolumeRGBA8` (density, temperature, soot, solid as RGBA8) exists but no renderer code calls it; the only 3D texture in the original renderer is the cloud noise. `appendInstances` is empty and carries the comment "SmokeField is now rendered directly as a 3D volumetric raymarched texture in Renderer" - that claim is **false** in the uploaded code. |
| 8 | Does the shader compile on Windows / DX11? | For `SmokeField`: there is no shader to compile. For the replacement (`kVolSmoke`, below): it compiles with glslang's HLSL front-end (cs_5_0 source to SPIR-V, validated by `spirv-val`) together with all 63 renderer entry points (53 in the Dev Test Mode variant). **It has not been compiled by Microsoft's FXC (`D3DCompile`) and has not run on DirectX 11.** Under Wine the real executable reached D3D11 device creation on a software device and then failed in Wine's own HLSL compiler on the first UI shader (`Buffer` keyword unsupported by vkd3d-shader), before the smoke shader was reached; `d3dcompiler_47.dll` was requested from the user and is still missing. |
| 9 | Why was the previous GPU smoke pass never executed? | Two separate reasons. (a) `SmokeField` never had a pass, and `Simulation::update` never steps it ("SmokeField disabled: pure CPU PBF particle smoke simulation"); `Particles::update` ignores the pointer it is given. (b) The phase-2 replacement does have a GPU pass, but the **Development edition forced Dev Test Mode at start-up** (`SINK_DEV_EDITION` set `devMode = true`), and Dev Test Mode skips the compute passes - so in the build that contains the Destruction Laboratory the volumetric smoke could never be drawn. Fixed in phase 3: the Development edition now starts on the standard DX11 renderer; `--dev` / `--dx10` still select Dev Test Mode. |
| 10 | Is the old fallback hiding rendering failures? | For `SmokeField`: in effect yes - the billboard puffs were all that ever rendered, while a code comment said a ray-marched volume was drawn. In the current game: no longer silently. A shader that fails to compile disables only that effect; it is written to the log, listed on the Video settings page ("Unavailable (shader failed on this PC, or skipped by Dev Test Mode - see the log)") and in the debug overlay ("SHADER FALLBACKS"). Dev Test Mode now logs that it skips the volumetric smoke. A player who never opens those pages could still miss it. |

## Decision

`SmokeField` was not extended. Its single non-conservative channel, collocated grid, fixed box that drops emissions, missing world-edit hook and missing renderer would each have needed a rewrite. The phase-2 solver `VolumeSmoke` (`docs/VOLUMETRIC_SMOKE.md`) already replaces it:
- a staggered (MAC) grid with a red-black projection;
- conservative van Leer flux advection with mass books (in = out + settled + dissipated + now);
- three channels (gas, coarse dust, fine dust) plus soot and temperature;
- windows that follow the emissions, with active-brick culling;
- solids re-baked from the live voxel world on every edit, including sub-cell walls through per-face blocking bits;
- a compute-shader ray-march composited with the scene depth.

`SmokeField` is left in the tree, unused, so the phase-1/2 history stays readable. It is not compiled into any smoke path.

## Phase-3 changes to the smoke

| Change | Status |
|---|---|
| The Development edition starts on the standard renderer, so the Lab shows the volumetric smoke | Implemented, compiled; not run on Windows |
| Closed doors (all real doors, including the elevator's landing doors) block the smoke; open or blown-off doors do not | Implemented, tested (DR5, E18: 8.15 units in the shaft with the landing door open, 0.00 closed) |
| Brick dust: coarse dust carries a conservative brick sub-density, advected with the same flux scheme, settled and thinned with it; the renderer gets its fraction as a tint (concrete grey .. brick red-brown) in the second channel of the heat texture (R8G8) | Implemented, tested in the solver and the packed texture (SP1: brick tint 1.00, concrete 0.00); the shader change is shader-checked, not run on a GPU |
| Nine named event profiles (`Particles::dustProfile`): explosion, concrete impact, concrete collapse, brick destruction, wood burning, fire, glass fragmentation, fine debris, heavy dust; each picks the volume kind, amount, throw and billboard layer | Implemented, tested (SP1, SP2) |
| Collapses carry their material: a brick building comes down in red-brown dust | Implemented, compiled |
| All 63 renderer entry points checked by an independent HLSL compiler (`tools/shadercheck`) | Done: 63/63 (standard), 53/53 (Dev Test Mode variant) |

## What the "shader check" does and does not prove

`tools/shadercheck` writes each entry point exactly as `Renderer::compile` assembles it (`kCommon` + the block, the same `#line` mapping, `SINK_DEV_DX10` for the Dev Test Mode variant). `tools/shadercheck/run.sh` compiles each one with `glslangValidator -D` (HLSL input) to SPIR-V and validates the SPIR-V. A deliberately broken copy is rejected, so the check is not vacuous.

It proves that the HLSL is well formed, its types and declarations are consistent and every entry point resolves. It does **not** prove:
- that FXC accepts the shader (FXC has its own limits, for example on loop unrolling, register counts and some intrinsics);
- that a DX11 driver runs it;
- anything about the picture it draws.

Those need a Windows machine with a GPU, or at least `d3dcompiler_47.dll` for an FXC run under Wine.
