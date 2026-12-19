# Volumetric smoke (`src/fx/VolumeSmoke.*`, `kVolSmoke` in `src/render/Shaders4.h`)

Smoke and dust from explosions, collapses, fires and burning materials are a 3D fluid, not billboards. This page says what it is, why it was chosen, what it costs, what was tested, and what was **not** verified.

## Approach

A **dense window with active-brick culling** (not a true sparse or adaptive grid): each emission point gets a regular staggered grid ("window") anchored at it, and inside a window only 8x8x8 bricks that hold smoke (plus a one-brick halo) are simulated. Windows are recycled least-smoke-first when the preset's limit is reached, and a point near an existing window is put into it.

Why a window and not a world-sized grid: a collapse needs about 0.5-1 m cells near the debris, which over a city is far beyond any memory budget; smoke that matters is near where it was made. Why not particles: particles cannot be made to fill a closed room and leave through a hole by themselves; a pressure solve does that for free.

| Preset | Cell | Window (cells) | Window (m) | Pressure iterations | Step | Vorticity | Active-cell cap per window | Windows | Ray-march steps |
|---|---|---|---|---|---|---|---|---|---|
| LOW | 1.00 m | 64 x 56 x 64 | 64 x 56 x 64 | 8 | 1/20 s | no | 24 000 | 2 | 24 (quarter-res render) |
| MEDIUM | 0.75 m | 80 x 64 x 80 | 60 x 48 x 60 | 12 | 1/30 s | yes | 90 000 | 3 | 40 (half-res) |
| HIGH | 0.50 m | 112 x 72 x 112 | 56 x 36 x 56 | 18 | 1/30 s | yes | 260 000 | 3 | 64 (half-res) |

"Classic" (setting value 0) keeps the old billboard smoke. The in-game setting is *Smoke Quality* (Classic / Low / Medium / High) on the Video page; the Low preset of the video presets selects Low, Medium and High select Medium, Ultra selects High. The weak-hardware "Dev Test Mode" renderer (not the Development edition of the game) skips the compute shaders, so it registers the volumetric smoke as disabled and the game keeps the classic smoke there.

## Physics

- **Fields:** velocity on the faces of a MAC grid; cell-centred density in three channels - gas (explosion, wood, fire smoke), coarse dust (settles at 0.30 m/s), fine dust and glass dust (0.06 m/s) - plus soot (darkness) and temperature.
- **Advection:** densities are advected with van Leer-limited finite-volume fluxes through the faces, sub-stepped so no face moves more than 0.3 cell. Blocked faces carry nothing and what leaves through the window edge is counted. Mass is conserved by the flux form, up to the density clamp (a cell the limiter drives slightly negative is set back to zero; that created mass is booked as `massClamped`, part of `massIn`, and is at round-off level in the tests). Velocity, soot and temperature use semi-Lagrangian lookups.
- **Forces:** buoyancy from temperature (Boussinesq, 8 m/s^2 per unit), weight of dust, curl-like noise turbulence, vorticity confinement (Medium, High), wind on smoke with open sky above it.
- **Order of a step:** forces -> vorticity -> advect velocity -> project (make it divergence-free) -> advect smoke with the projected field. (The first version projected before advecting the velocity, so the field that carried the smoke was not divergence-free; found by the independent review and changed.)
- **Pressure:** red-black Gauss-Seidel projection, in place and warm-started; zero pressure at the window edge (open), zero flux through blocked faces. Divergence sources model the gas expansion of a blast and the thermal expansion of hot emissions - this is what pushes smoke out of a hole in a closed room.
- **Solids from the live voxel world:** each cell carries a solid bit (at least half of its voxels, or under the terrain) and three "blocks flow along this axis" bits for walls thinner than a cell (85 % of the cell cross-section covered). The world logs which chunks were edited; the affected bricks are re-baked, so a wall that has just been blown open is open for the smoke on the same frame. The bake skips chunks that are empty or not loaded.
- **Dissipation:** 0.6 % per second, plus settling of the dust. Bricks that thin out to nothing are cleared and **booked**; a window that is recycled books its remaining smoke. The books `massIn = massOut + massSettled + massDissipated + massNow` balance in every test to the tolerance the tests use (0.2 % of `massIn` in the scenes, printed to four decimals in P15 / P16); "exactly" would overstate it (single-precision fields, the clamp above).

## Emission (what feeds it)

| Source | What is emitted |
|---|---|
| Explosion (radius r) | `emitBlast`: a cloud about 1.4 r across at roughly the density where dust reads as opaque (gas + 0.8x dust + 0.35x hot fire smoke), and a divergence source for the gas expansion |
| Collapse of a piece of mass m | six ring emitters on the ground + one above: about 1.6 units of dust per tonne (cap 12 000), thrown outwards at 3.5 m/s |
| Burning / burn-out | wood or fire smoke with heat; room fires use a larger, slower emitter |

Fire, flash, sparks, embers and the small impact dust puffs remain billboard particles.

## Rendering (`Renderer::renderVolumeSmoke`)

A compute shader marches each window's crop box against the scene depth, mixes the three channels, erodes the density with the cloud noise (soft, wispy edges), lights it with the sun shadow factor and a short self-shadow march, adds the glow of hot gas, and writes in-scatter and transmittance to a low-resolution target that is composited with the existing cloud composite. LOW renders at quarter, MEDIUM and HIGH at half resolution. If the shader fails to compile on the player's machine, "Volumetric smoke" is added to the disabled-effects list and the game falls back to billboard smoke.

## Performance - measured, and what that does and does not say

Measured on the 2-vCPU, no-GPU build machine, CPU solver only (`docs/PERFORMANCE_REPORT.md` has the tables):

- Solver step cost per active cell is about 1 microsecond; a 30 000-cell cloud costs 25-30 ms per step on this machine at LOW. **Frame hitches of that size would occur on a machine this slow at the largest collapses.** A faster machine will be several times quicker; how many times is not known.
- The **automatic degrade** keeps a slow machine playable: a step over its budget (8 / 12 / 18 ms) first lengthens the step (up to x2.5, the smoke updates less often), then shrinks the active-cell cap to 60 %; cheap steps give both back. The degrade does not shorten an individual step, so the hitch itself remains; it only makes hitches rarer.
- Not done: running the step on a worker thread, or slicing a step over several frames, which would remove the hitch. It is on the list in `KNOWN_ISSUES_AND_INCOMPLETE.md`.

## Tests

| Test | What it checks |
|---|---|
| P15a-f | Abstract closed room with a hole, fire and blast, three presets: fills, holds (92 % after 12 s, 0.000 % through the walls), books exact, outflow through the hole only, step time bounded |
| P16a-c | The same on a **real voxel concrete room** with the engine's own explosion and the solver bound to the live world |
| S-H | Closed room filled by the game's own smoke emitter, **cut-away picture**, wall blown out by the real explosion: nothing outside before, flow through the hole on its side, nothing inside the three intact walls |
| S-F | 9 m blast: peak, +1 s and +10 s smoke mass (does not vanish), cell cap respected |

## Limits (honest)

- **Sealed rooms and the pressure solve.** In a room with no open face the pressure problem has no solution when a divergence source (gas expansion) is present (the compatibility condition is violated); the iteration stays bounded and warm-started, but it is not converging. The room still holds its smoke because blocked faces carry no flux, not because the projection is "right". Nothing was done about it (a real fix subtracts the mean divergence of a closed region or models compression).
- **Windows.** A smoke point more than 4 cells outside every window gets a window of its own (at most 2 / 3 / 3 windows at LOW / MEDIUM / HIGH); when all are in use the one with the least smoke is recycled, its remaining smoke is booked as dissipated, and it vanishes visibly. (Before the review a point up to 0.6 window widths away, ~38 m at LOW, was moved into the nearest window.)
- **Auto-degrade is wall-clock driven**, so a performance run is not reproducible. It is off in the correctness scenes and in P15 / P16.
- **Thin walls.** A wall thinner than a cell blocks flow when it covers 85 % of the cell cross-section; a one-voxel gap or a diagonal wall is not represented exactly. At LOW (1 m cells) a 12.5 cm window frame is invisible to the solver.
- **Thread safety.** `VoxelWorld::takeEdited() const` mutates a `mutable` set and `VoxelWorld::get` a one-chunk cache; everything is on the main thread today, so there is no race, but these `const` methods are not safe to call from a worker.
- **The GPU pass in the weak-hardware (Dev Test Mode) renderer is off**, the game keeps classic billboard smoke there. In normal mode the pass is on by default (Smoke Quality: Low) although it has never run; Options -> Video -> Smoke Quality -> Classic turns it off. Smoke is composited with opaque depth only, so it is drawn over water and glass.

- Never run on a GPU. The shader passes a Slang HLSL front-end check; that is not D3DCompile. The look, the brightness, the performance of the pass and the compositing order are **unknown**.
- At LOW the 1 m cell cannot resolve a 0.25 m wall: smoke sits in the cells that hold it and reads (interpolated) up to about one cell outside. The pictures in `Evidence/Phase2` show that as a faint halo round a closed room. Real smoke through the wall is zero (tested), the halo is a resolution effect.
- A window is 56-64 m wide and 36-56 m high; a big plume that leaves it is cut off (its mass is booked as "out"). The pictures of scene F show the plume reaching the top of the LOW window.
- Fire-driven outflow has no inflow at the other height (no neutral plane), so a burning room pushes a few percent of its smoke out in 12 s rather than exchanging air.
- Smoke is not hidden by terrain except as a solid for the flow, and receives scene shadows only through the sun shadow factor.
