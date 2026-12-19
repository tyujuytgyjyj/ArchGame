# ArchGame development history (phase notes)

> Moved from the old top-level README so the new README can be a short, accurate entry point. This file is the chronological record of phases 3-12 and later work; some numbers in it predate later changes (for example the voxel size is 0.125 m in the code, not the 0.25 m quoted in older notes - see docs/ARCHITECTURE.md). Nothing was deleted.

# (original title: ArchGame rebuild in progress)

Sandbox game: Teardown-style voxel destruction, a coastal 8 x 8 km city, a
GTA-style ocean/sky renderer (Direct3D 11) and a War Thunder-style flight model.
Built in phases. This tree contains **Phase 2 (city generator + world loader)**,
**Phase 3 (voxel destruction core, physics, sandbox tools, audio, UI)**,
**Phase 4 (the full Direct3D 11 renderer: FFT ocean, beach sand, physically
based sky with volumetric clouds and a day cycle, cascaded shadows, GTAO, TAA,
bloom, motion blur, auto exposure and colour grading)** and **Phase 5 (visual
fixes for water, sand, night and clouds; the 6-DOF flight model with three
aircraft you can fly from the airbase)**. Phase 6 (missions, money, bots,
BM-21, ICBM, AK/RPG, Humvee) comes next.

```
tools/citygen/        Python city generator (replaces build_mega_city_8km_293.py)
src/core/             math, jobs (worker threads), settings + settings.ini, logging
src/world/            loader for the generated world files
src/voxel/            chunk streaming + edit persistence, greedy mesher (AO), terrain tiles/craters
src/physics/          Jolt Physics wrapper (static chunk colliders, terrain tiles, contacts)
src/destruction/      carving, structural integrity, rigid pieces, fracture, debris, fire, budgets
src/fx/               particles + dynamic lights
src/audio/            synthesised sound bank, 3D mixer, waveOut output
src/game/             simulation wiring, player, props, the six tools, game flow, deformable sand
                      (SandField), aircraft in the world (AircraftGame.cpp, AircraftMesh.cpp)
src/flight/           flight model (FlightModel.cpp) and pilot layer (Pilot.cpp: mouse aim, FBW, assists)
data/aircraft/        aircraft definitions (.acf text files): p51d, f16c, b52h
src/ui/               Minecraft-style UI, HUD, main/pause/settings menus
src/render/           Direct3D 11 renderer + HLSL (compiled at run time, cached in shadercache/);
                      Renderer4.cpp holds the Phase 4 passes, Shaders4.h their compute shaders
src/platform/         Win32 window, raw mouse input, frame loop
tools/worldcheck/     verifies the generated world
tools/destructiontest headless destruction/physics scenarios with checks and timings
tools/gametest/       headless run of the real game (menus, player, all tools, sand, lighting, aircraft) with scripted input
tools/flighttest/     headless flight-model tests against reference performance (numbers below)
tools/sandtest/       deformable-sand tests (prints, ruts, slumping, save / reload, erosion)
tools/shadercheck/    strict HLSL validation of all 44 shader entry points (vkd3d = Wine's fxc-compatible compiler)
third_party/          Jolt Physics 5.2.0 (MIT), miniz (MIT), font8x8 (public domain)
docs/                 WORLD_FORMAT.md, previews
```

## 1. Generate the city

```bat
pip install numpy
python tools\citygen\citygen.py --out world --previews
```
About 95 s on 2 cores (30-40 s on a typical 6-8 core desktop); writes ~81 MB to
`world/`. See `tools/citygen/README.md` for options.

## 2. Build (Windows, Visual Studio 2022)

From an "x64 Native Tools Command Prompt for VS 2022":
```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target archgame
```
Copy (or move) the `world` and `data` folders next to `build\Release\archgame.exe`,
or pass the world folder on the command line: `archgame.exe D:\path\to\world`
(`data\aircraft` is always read from next to the exe).

Requirements: Windows 10/11 (Windows 7/8.1 work with the Universal C Runtime
update), a Direct3D 11 GPU (feature level 11_0; 11_1 is used when present).
Shaders are compiled at first start with the system `d3dcompiler_47.dll` and
cached in `shadercache\` (first start takes a few seconds longer). If no
hardware device can be created the game falls back to the WARP software
renderer (very slow, but it starts). Errors go to `archgame.log` and a message box.

Linux/macOS: `cmake -S . -B build && cmake --build build` builds the engine
library and the headless tools (`destructiontest`, `gametest`, `worldcheck`);
the game window itself is Windows-only (Direct3D 11).

## 3. Run

`archgame.exe` -> loading screen -> main menu -> **Play Sandbox**. You start on
the airbase apron next to the HQ (the spawn of the original game), facing the
HQ terminal; the city lies to the east. Dying (explosions, falling, falling
debris, drowning, fire) respawns you at the airbase after 6 s or with the
Respawn button. Settings are saved to `settings.ini`
next to the exe. The default preset is **Low** and is never raised
automatically.

### Controls (all rebindable in Settings > Controls)

| Action | Default |
|---|---|
| Move | W A S D |
| Jump / fly up | Space |
| Crouch / fly down | Ctrl |
| Sprint / fly fast | Shift |
| Use tool | Left mouse (hold for the rifle) |
| Alternate use | Right mouse (charge size, release the wrecking ball) |
| Tools | 1 Explosives, 2 Rocket launcher, 3 Rifle, 4 Wrecking ball, 5 Car launcher, 6 Hammer; mouse wheel cycles |
| Detonate all charges | G (they go off as a chain) |
| Reload | R |
| Clean up charges and wrecking balls | E |
| Fly mode | V |
| Cycle time of day | T |
| Engineering telemetry (performance, weather / water, player / world) | F3 |
| Thunderstorm on / off (full strength in about 2 s; again to clear gradually) | F2 |
| Rain: off / light / heavy | F10 |
| Fold / unfold the objectives panel | J |
| Screenshot (BMP into `screenshots/`) | F12 (was F2; old settings files are moved automatically) |
| Fullscreen | F11 |
| Pause / menus | Esc |
| Get into / out of an aircraft | F (next to it; out only when stopped on the ground) |

### Flying (Settings > Controls, "Key Page: Aircraft")

| Action | Keyboard / mouse | Gamepad (XInput) | Joystick |
|---|---|---|---|
| Aim (mouse-aim mode) | move the mouse | - | - |
| Pitch | S (up) / W (down) | left stick Y | stick Y |
| Roll | A / D | left stick X | stick X |
| Rudder | Q / E | right stick X | twist / pedals (R axis) |
| Throttle | Mouse wheel or Shift / Ctrl (hold) | RT / LT | throttle lever (Z axis) |
| Afterburner / WEP | throttle past 100 % (the top 9 % of the range) | RT | lever fully forward |
| Guns | left mouse | A | button 1 |
| Bombs | Space or right mouse | B | button 2 |
| Gear | G | Y | button 3 |
| Flaps (up / takeoff / landing) | X | X | button 4 |
| Air brake | H | LB | button 5 |
| Wheel brakes | B (hold) | RB | button 6 |
| Trim nose up / down | Down / Up arrow | D-pad down / up | - |
| Engine start / stop | I | - | - |
| Camera: chase / cockpit | V | Back | - |
| Free look | C (hold) + mouse | - | - |
| Mouse aim <-> manual | M | - | - |
| Flight data (forces, sections) | F4 | - | - |

Gamepads are found through XInput (loaded at run time, nothing to install) and
joysticks through the Windows joystick API; both are picked up when plugged
in, with dead zones. In **Mouse Aim** you point the camera and the
"instructor" flies the aircraft there (keys still override it on their axis).
In **Manual** the keyboard / gamepad / joystick move the control surfaces.

### Tools

* **Explosives** - stick C4 on walls, floors or loose pieces; right click picks
  Small / Medium / Large / Huge; G detonates everything in a staggered chain.
* **Rocket launcher** - 4 rockets per magazine, explodes on buildings, pieces,
  props, terrain or water.
* **Rifle** - 30 rounds; shatters glass panes, chips plaster, wood and brick,
  knocks loose pieces around.
* **Wrecking ball** - a 6 t ball on a crane rope that follows your view: swing
  the camera to swing it; right click lets it fly.
* **Car launcher** - throws a random city car (a real voxel body that breaks).
* **Hammer** - knocks out voxels up close.

## 4. Tests

```bash
build/linux/destructiontest world low      # or medium / high / ultra; scenarios: collapse slab blast ram barrage edges fire
build/linux/gametest world                  # real game, scripted input, no window (GT_AIR=1: aircraft part only)
build/linux/flighttest                      # flight model vs reference data (FT_ONLY=f16c, FT_VERBOSE=1)
build/linux/sandtest                        # deformable sand
```
All four pass on this version (Linux build; the Windows exe is built from the
same sources with MinGW-w64 / zig and was not run here - no Windows or GPU).
### Shader validation (fxc-style)

glslang accepts HLSL that Microsoft's compiler rejects (it let `cbuffer Pass`
through), so the shaders are checked with **vkd3d-shader 1.14**, Wine's
fxc-compatible HLSL compiler (HLSL -> DXBC, vs_5_0 / ps_5_0 / cs_5_0), built
with fxc's case-insensitive `pass` keyword:

```bash
tools/shadercheck/build_vkd3d_hlslc.sh <wine-10.0>/libs/vkd3d ./hlslc   # vkd3d ships inside the Wine 10 source
python3 tools/shadercheck/check.py ./hlslc .
```

`check.py` compiles exactly the text the game hands to D3DCompile (the
`#line` directives, kCommon and the block). It also runs a case-insensitive scan
for fxc keywords and reserved words (`pass`, `technique`, `sample`, `line`,
`point`, `texture`, `sampler`, `vector`, `matrix`, `half`, `string`, ...)
used as names. On the old source it reports the exact error you saw
(`37:9 unexpected KW_PASS`); on this version, all 44 entries compile with no
errors and no warnings.

vkd3d gaps (valid fxc HLSL the checker works around, reported honestly):
it does not implement `GroupMemoryBarrierWithGroupSync()` (blanked out for the
FFT shader only), it does not support `StructuredBuffer` (the shaders use typed
`Buffer<float4>` instead, which fxc also accepts) and it crashes on local arrays
in some shaders (avoided in the code; a crash is reported as a failure).

`destructiontest` checks: no NaN states, no bodies below the terrain, no
"exploding" speeds (> 90 m/s), debris and fire budgets respected; and prints
frame-time breakdowns.

## 5. What Phase 3 contains

* 25 cm voxels in 8 m chunks streamed from `voxels.pak` around the player;
  edited chunks are kept (compressed) when they unload, so damage persists.
* Greedy meshing with per-vertex ambient occlusion on worker threads; static
  collision meshes for Jolt are built on the workers too.
* Carving with material hardness (glass blows out ~2.4x further than concrete,
  steel and reinforced concrete resist, foundations only break under heavy bombs).
* Incremental structural integrity: after every change the touched area is
  searched toward the ground (lowest voxels first) through load-bearing
  material; weak material (glass, plaster, foliage, fabric) cannot carry load
  across more than 2 voxels. Floating parts become Jolt rigid bodies with mass,
  centre of mass and inertia from per-material densities and a box-decomposed
  collider. The search is time-sliced (3-12 ms per frame by quality), so a cut
  skyscraper top (2.5 million voxels) is detected over a few frames instead of freezing the game.
* Interior walls attached only to the falling part go with it; weak voxels
  under heavy pieces are crushed by the weight (load shared between contacts).
* Pieces spawn kinematic and are released only after the static colliders they
  came from have been rebuilt, so nothing starts inside stale geometry.
* Impacts carve the static world and fracture the moving piece (re-split into
  connected components); body-vs-body impacts use the reduced mass.
* Body budget: sleeping pieces are baked back into static voxels after a few
  seconds; over budget the oldest sleeping (then smallest moving) ones go first.
* Debris fragments with their own collision against voxels and terrain, fire
  that spreads through wood/fabric/foliage, terrain craters and scorch.
* Particles (fireballs, smoke, dust, sparks, glass, shockwaves, splashes,
  tracers), explosion lights, camera shake, flash and FOV punch, 3D audio with
  distance filtering and speed-of-sound delay for far explosions.
* Minecraft-style settings menu (Video, Audio, Controls with rebinding,
  Gameplay, Debug), tooltips on every option, live apply, `settings.ini`.

## 5b. Spawning (fixed after Phase 3)

The game now has a separate spawning step used for Play, respawn after death
and returning from the main menu: it streams the airbase, waits until the
voxel regions, their static colliders, the terrain collision tiles and the
prop colliders around the spawn exist, searches a free spot on the ground (no
voxels, props or loose pieces in the player's capsule, flat ground, not on a
roof), lets the character settle for 0.6 s behind a black fade and then hands
over control. The main menu orbits the airbase so the area stays loaded.
The root cause of the Phase 3 glitches: the menu streamed downtown, and a
terrain-collision tile scheduler bug rebuilt the same corner tiles every
frame, so the airbase ground had no collision when you pressed Play.
`gametest` checks first spawn, respawn after death, respawn with the spawn
point blocked by a concrete block, respawn after dying 2.4 km away, and
spawning after idling in the menu (position, height, standing still, not
inside voxels).

## 5c. What Phase 4 adds (all scaled by the Video settings, nothing removed on Low)

| Feature | Low | Medium | High | Ultra |
|---|---|---|---|---|
| Sun shadows (cascades x size, distance) | 1 x 1024, 60 m | 2 x 1536, 120 m | 3 x 2048, 250 m | 4 x 2048, 450 m |
| Ocean | Gerstner + refraction, absorption, shore foam | FFT 64 + crest foam + caustics | FFT 128 + SSR | FFT 256, more SSR steps, subsurface glow |
| Clouds | painted layer | volumetric 1/4 res, 32 steps | 1/2 res, 48 steps + detail | 1/2 res, 64 steps |
| Ambient occlusion | voxel AO | + SSAO (half res) | + GTAO (half res) | + GTAO (full res) |
| Anti-aliasing | FXAA | FXAA | TAA | TAA |
| Bloom / motion blur | off / off | on / off | on / low | on / high |

Always on: physically based sky (Rayleigh + Mie single scattering, recomputed
into a 256x128 lookup every frame on Medium+ and every 4th frame on Low), sun
and moon disks, stars, aerial perspective and height fog, sun colour from the
same atmosphere, sky-lit ambient light, cloud shadows, ACES tonemapping with
auto exposure, the "Miami" grade (teal shadows, warm highlights), beach sand
with wind ripples, sparkle, wet/dry sand, footprints that stay where you
walked (64 m around you), shells/seaweed/pebbles/driftwood scatter, and
underwater caustics. Gameplay settings add **Day Cycle** (24-minute day) and
**Weather** (cloud cover).

## 5d. What Phase 5 adds

### Visual fixes (everything still scales with the Video settings; Low stays the default)

* **Ocean** - no more grid or tiling: a camera-centred clipmap mesh (nested
  rings, each level twice the size of the last, geomorphed at the borders so
  nothing pops) reaching ~25 km; finest spacing 0.4 / 0.3 / 0.2 / 0.15 m
  (Low..Ultra). Waves come from 2 (Low, 64x64) or 3 (Medium+, 128 / 256) FFT
  cascades with incommensurate patch sizes (431 / 77.7 / 17.9 m) splitting one
  Phillips spectrum, so the sum never visibly repeats. Per-pixel detail normals,
  Fresnel sky + sun reflections with glitter, deep-to-shallow absorption from the
  real sea-floor depth, soft crest and shore foam, swell that varies across the
  bay, and a smooth shoreline with a wet-sand band and a swash line.
* **Sand** - a real deformable surface (`SandField`): 5 cm height samples in
  16 m tiles around you. Footprints (depth + raised rims, deeper when running or
  landing, shallower on wet sand), tyre ruts with side berms, drag marks, skid
  marks, aircraft wheel tracks and explosion pits. Displaced sand is pushed to
  the rims and slumps to its angle of repose (~33 degrees dry, steeper wet).
  Near you the terrain is drawn with a fine mesh (12.5 / 6 cm) that follows the
  sand height, with grain normals, micro-shadows, sparkle, wet/dry colour, a
  damp swash line, colour variation and wind ripples (parallax on High+). Shells,
  seaweed, pebbles and driftwood are real meshes that get pressed in or kicked
  when you walk over them (their state is saved too).
* **Persistent tracks** - every touched tile is written to
  `world_save/sand/t_X_Z.sand` (compressed, ~5 KB per walked-on tile in the
  tests) when it leaves memory, every 30 s and on exit, and loaded again when you
  come back. Memory is bounded (64 + 64 x Sand Detail tiles resident: 13 MB on
Low up to 52 MB on Ultra),
  disk grows only with the area you actually disturb. **Sand Erosion** (Gameplay,
  off by default) lets waves flatten the swash zone and wind round off dry tracks.
* **Night** - properly dark: exposure is no longer allowed to lift the night to
  daylight levels, the "Miami" grade fades out at night, and only very dark
  pixels get a slight scotopic blue shift. Moonlight is a cool, soft, directional
  light with shadows; starlight adds a faint bluish fill. Street lamps switch on
  at dusk as warm pools of light (lit windows glow), and lamps, fires,
  explosions and aircraft lights are all real lights through **clustered lighting** (Light Quality: 96 /
  192 / 384 / 768 lights). Dusk and dawn blend smoothly (see the gametest
  lighting table).
* **Clouds** - a large-scale weather map (domain-warped noise) decides coverage
  and type: cumulus heaps, flat stratus sheets and high cirrus, all drifting with
  the wind and evolving over time; larger and without visible repetition. The
  flat (Low) layer uses the same weather map.

### Flight model (src/flight)

* Rigid body with 6 degrees of freedom and a full inertia tensor (including the
  roll-yaw product), integrated at 240 Hz.
* Every wing panel, tail surface and fin is its own aerodynamic section with its
  local airflow (body rates, propeller slipstream and swirl, wing downwash on the
  tail): finite-wing lift slope, smooth stall and flat-plate post-stall, induced
  drag with ground effect, profile drag, pitching moment, flaps, and controls
  whose authority depends on dynamic pressure.
* ISA atmosphere; IAS from TAS with the compressible pitot formula; Mach
  effects (Prandtl-Glauert, critical Mach, wave drag that depends on wing
  thickness, loss of control power and stiffening in the transonic range).
* Piston engine + constant-speed propeller (power with altitude and the
  supercharger's critical altitude, rpm, thrust vs airspeed, tip losses, torque,
  P-factor, gyroscopic precession). Jet engines with spool-up time, ram effect,
  afterburner and inlet / burner limits.
* Fuel burn and mass, gear (spring / damper struts, tyre friction, brakes,
  nose-wheel or tail-wheel steering, gear that breaks in hard landings or when
  lowered too fast), air brakes, trim, structural limits (over-G and over-speed
  damage), stalls, spins and recovery.
* Pilot layer: mouse-aim instructor, fly-by-wire for the F-16 (G and roll-rate
  command, AoA limiter), and assists per realism level.
* **Realism** (Settings > Gameplay > Flight Realism): Arcade / Realistic /
  Simulator. The physics are identical; only assists and G effects change.
  **G Blackout** (Realistic and Simulator): sustained high G narrows and darkens
  the view and finally knocks the pilot out (G-LOC: no control for a few
  seconds); strong negative G gives a redout.
* Aircraft are plain text files in `data/aircraft` (geometry, airfoils, engines,
  gear, contact points, guns, bombs, fuselage shape); new ones need no code.
  Included: **P-51D Mustang**, **F-16C Fighting Falcon**, **B-52H Stratofortress**.

### In the game

* The P-51 and F-16 stand on the apron behind the spawn point, the B-52 at the
  runway threshold (it needs the whole runway). Walk up and press **F**.
  Engines start with **I** (automatically in Arcade). Take off north along the runway.

### Phase 5 hotfix (aircraft engine startup)

* **Fixed parked aircraft engines staying permanently off (`ENGINE OFF (I)`):**
  `Game::placeAircraft()` initialized parked aircraft with
  `p.fm.engineRunning = false`, while `FlightModel::step()` previously checked
  `bool run = engineRunning && in.engineOn && ...` without updating
  `engineRunning` from the pilot's `in.engineOn` command. As a result, neither
  Arcade auto-start nor pressing **I** could start a parked aircraft's engine.
  `FlightModel::step()` now updates
  `engineRunning = in.engineOn && fuelOk && damageEngine < 0.95f` directly each
  step, and `gametest` now verifies engine start/stop/restart on a parked
  aircraft without resetting `FlightModel::init()`.

### Phase 5 updates (War Thunder-style controls + custom B-52H model)

* **Simpler War Thunder-style flight controls:**
  * Default **Flight Realism** is now **Arcade** (with **Mouse Aim** enabled by
    default), so engines start automatically when you enter an aircraft and
    landing gear retracts automatically once you climb past 25 m AGL.
  * **Mouse wheel** now adjusts throttle smoothly (+10% per notch, up to
    WEP/AB) alongside faster `Shift` / `Ctrl` throttle ramping.
  * Upgraded the Mouse Aim instructor (`src/flight/Pilot.cpp`) with a smoother
    roll-in threshold, stronger automatic wings-leveling, direct fine-pitch
    tracking to eliminate nose bobbing/sagging, and smoother runway takeoff
    rotation and taxi steering.
* **Custom Boeing B-52H 3D model (`data/aircraft/b52h.smesh`):**
  * Replaced the procedural B-52H airframe with the user's custom
    `boeing_b-52_stratofortress.glb` model, pre-baked into the engine's binary
    `SmoothMesh` format (`data/aircraft/b52h.smesh`: 21,282 opaque body
    vertices / 16,546 triangles + 110 translucent cockpit-glass vertices / 70
    triangles, with GLB PBR textures and colors baked to linear vertex colors
    and aligned 1:1 to `b52h.acf` body coordinates).
  * `AircraftMesh.cpp` automatically loads `<aircraft>.smesh` when present next
    to its `.acf` file while preserving landing gear, exhaust flames, bombs,
    navigation lights, and voxel collision probes (P-51D and F-16C continue to
    use their procedural meshes).
* Chase and cockpit cameras, free look, buffeting near the stall, at transonic
  speed and on the ground; the HUD shows IAS / TAS / Mach, altitude and radar
  altitude, vertical speed, G, AoA, heading tape, throttle (WEP / AB), rpm or N2,
  fuel, gear / flaps / brakes / trim, ammunition and bombs, the flight-path
  marker, the mouse-aim circle, a CCIP bomb pipper, and warnings (stall,
  overspeed, over-G, pull up, gear, engine, damage). **F4** opens the flight-data
  panel: atmosphere, rates, all forces and moments, and every section's AoA,
  CL and stall state, also drawn on the aircraft.
* Guns (P-51: six .50 cal; F-16: 20 mm cannon with explosive rounds) chip and
  break voxels, light props and debris, dig small pits in the sand and splash in
  the sea. Bombs (P-51: 2, F-16: 4, B-52: 28 Mk 82 in a ripple) blow real
  craters. Flying into a building at speed destroys the aircraft and blows a hole
  through the wall (a B-52 punches deep); hard landings break the gear, a crash or
  ditching at speed kills the pilot (respawn at the airbase). Explosions near
  aircraft damage or destroy them. Wrecks burn and are replaced at their parking
  spot after 45 s.
* Navigation lights, strobes, landing lights at night and the afterburner glow
  are real lights; engines, afterburner, guns, airflow and bomb whistles have
  synthesised 3D sounds.

### Flight test results (`flighttest`, all PASSED)

Reference windows are from public data (flight manuals, test reports); the
B-52 runs light (~132 t instead of 220 t), so its takeoff and climb are much
better than the book figures for a loaded bomber.

| | P-51D | F-16C | B-52H |
|---|---|---|---|
| Takeoff roll / lift-off IAS | 451 m / 196 km/h | 377 m / 315 km/h (mil) | 730 m / 261 km/h |
| Climb 1000-2500 m (military) | 14.9 m/s | 89 m/s | 38.9 m/s |
| Top speed low / high (TAS) | 613 km/h / 713 km/h at 7.6 km | 1489 km/h / 2171 km/h (M2.04) at 11 km | 1091 km/h / 985 km/h (M0.90) at 9 km |
| Stall clean / landing config (IAS, power off) | 170 / 172 km/h | 269 / 241 km/h (FBW AoA limit) | 247 / 231 km/h |
| Sustained 360 turn at 1000 m | 23.6 s (2.5 G) | 20.4 s (5.6 G) | 40.9 s (2.0 G) |
| Speed loss in a hard turn | 6.5 km/h/s at 4 G | 16.5 km/h/s at 7 G | (2 G: gains speed, descends) |
| 40 degree dive 7000 -> 2500 m | M0.81 | M1.30 | M0.96 |
| Landing: touchdown / roll with brakes | 188 km/h, 0.7 m/s sink / 272 m | 298 km/h, 2.4 m/s / 864 m | 271 km/h, 2.6 m/s / 1103 m |
| Spin | entered, recovered 1.1 s after input, 151 m lost | (FBW prevents) | (not tested) |
| Mouse aim: 90 degree turn | 3.9-4.3 s, < 150 m height loss | 5.5 s | 13.3 s |

`gametest` flies the P-51 in the real game: walk up, get in, get out, take off
from the runway (546 m roll with takeoff flaps and a cautious test autopilot), climb to
290 m, strafe (156 rounds, all impacts registered), drop a bomb (crater), then
fly into the hangar at 400 km/h: the aircraft is destroyed, ~1300 wall voxels
are removed, the pilot dies and respawns.

## 6. Expected performance on Low (honest estimate)

Measured here: the headless test runs the full city on Low with these CPU
costs per frame on a 2-core cloud VM (no GPU work): average 1-3.5 ms for
simulation, streaming and destruction; spikes of 50-90 ms once when a whole
skyscraper top (2.5 M voxels) detaches; 5 s to load the start area; ~0.9 GB
of RAM. Rendering could not be measured: there is no GPU in this environment.

For an old PC (for example a 4-core CPU from ~2012 and a GTX 650 / HD 7750
class GPU, 1280x720 or 1600x900):
* Walking and moderate destruction on Low: roughly **40-60 fps**; small
  explosions should not cost frames.
* Big collapses: expect a visible hitch (one frame of ~0.1-0.2 s) when a tall
  building detaches, and 30-45 fps while large pieces and debris move.
* First start: shader compilation adds a few seconds; later starts use the cache.

Which Low settings save the most (largest first):
1. **Render Distance 96 m** - chunk count, RAM, VRAM, physics colliders and draw
   calls all scale with its square (Medium's 160 m loads 2.6x more chunks).
2. **Resolution Scale 67 %** - less than half the pixels; the HUD stays sharp.
3. **Destruction Quality Low** - at most 40 rigid pieces, 48-box colliders,
   3 ms structural search per frame, 400 burning voxels.
4. **Debris Limit 300** - CPU collision for each fragment and the particle budget.
5. Shadows Low (one 1024 cascade to 60 m): about 1-3 ms on an old GPU plus
   CPU draw calls for the shadow pass. **Shadow Quality Off gives back the
   Phase 3 cost** if Low with shadows is too slow on your PC.
6. Clouds Flat, Water Low, AO Off, FXAA, Bloom and Motion Blur Off: the
   compute passes (FFT, cloud ray-marching, GTAO, TAA) are all skipped.

Phase 4 on Low adds roughly 1.5-4 ms per frame on an old GPU compared with
Phase 3 (shadow cascade, depth/colour copies for the water, sky lookup,
auto exposure). Expect a few fps less than in Phase 3 on the same settings;
Medium and above are meant for mid-range and better GPUs (FFT 128 + volumetric
clouds + GTAO + TAA is roughly 6-10 ms on a GTX 1060-class card at 1080p -
an estimate, not a measurement).

Ultra needs a strong machine: 384 m render distance loads ~15x the chunks of
Low (several GB of RAM and >1 GB of VRAM for voxel geometry).

**Phase 5 on Low** adds, by estimate (again: no GPU here to measure):
* Ocean: Low now runs two 64x64 FFT cascades (Phase 4 Low used Gerstner waves)
  and a finer clipmap mesh (~8 k vertices): about 0.3-0.8 ms on an old GPU.
* Sand: the near-terrain mesh within 64 m and the sand textures (small uploads
  only when tracks change): about 0.3-0.7 ms GPU; the sand simulation is
  ~0.1 ms CPU per footprint / track stamp.
* Clustered lights (96 lights on Low): one small compute pass, about 0.2-0.4 ms.
* Aircraft: 19 k vertices for all three types, ~40 draw calls per visible
  aircraft; the flight model costs ~0.05 ms CPU per flying aircraft (240 Hz),
  parked aircraft cost nothing.
* Flying fast streams the city much faster than walking; expect occasional
  streaming hitches at low altitude and high speed on an old CPU / HDD.
In total expect roughly 1.5-3 ms more per frame than Phase 4 on Low, i.e.
**35-55 fps** on the GTX 650 / HD 7750-class example above. If that is too
slow: Water Quality is already the lowest; Light Quality Low and Sand Detail
Low are the defaults; lower Render Distance / Resolution Scale first.

## 7. Known limitations (Phases 3-5)

* The Phase 4-5 passes are compile-checked (MinGW/clang), and all 44 shader
  entry points pass vkd3d (fxc-compatible). They have **not been
  run on a GPU** here (no GPU, and Wine is unusable here), and vkd3d is close to
  fxc but not identical.
* **Shader errors and fallbacks.** Compiler errors now name the file and line,
  e.g. `kVoxel.hlsl(37,9): error X3000 ...`. The full text goes to
  `archgame.log`, and the exact source is saved as
  `shadercache\failed_<file>_<entry>.hlsl`.
  * Required shaders (voxels, terrain, sky, water, cubes, particles, LOD, UI,
    tonemap/copy) still stop the game with that message.
  * Optional effects are switched off alone, and the game continues:

    | Effect | Falls back to |
    |---|---|
    | Shadows | none |
    | Sky scattering LUT | gradient sky |
    | Volumetric clouds | flat cloud layer |
    | FFT ocean | Gerstner waves |
    | GTAO | off |
    | TAA | FXAA |
    | FXAA | none |
    | Motion blur | off |
    | Bloom | off |
    | Auto exposure | fixed exposure |

  * Disabled effects are listed in red in Settings > Video and in the F3 debug
    overlay. Your settings.ini is not changed.
  * To test this path, start the game with the environment variable
    `ARCHGAME_FAIL_SHADER=kClouds` (comma-separated block names such as
    `kGtao,kTaa`). It breaks those blocks on purpose.
* Compiled shaders are cached by a hash of their full source, so the fixed
  shaders recompile once automatically. Deleting `shadercache\` is never
  needed, but it is safe.
* Screen-space AO is multiplied onto the lit image (it also darkens direct
  sunlight slightly); there is no depth pre-pass.
* TAA reprojects with camera motion only; fast moving pieces can ghost a
  little (neighbourhood clamping limits it). Motion blur is camera-only too.
* Screen-space reflections only show what is on screen; off-screen parts fall
  back to the sky.
* The ocean is a height field: no breaking waves that curl over, no splashes
  from waves hitting rocks; shallow water damps the waves using the sea-floor
  depth but does not refract them.
* Sand: tracks are height changes of a 5 cm grid (no overhangs, no individual
  grains); beyond the fine window (64-192 m) they show as a coarse 40 cm relief,
  beyond 256-768 m they are not drawn (still saved). The save folder grows with
  the area you disturb (~5 KB per 16 m tile walked on, more for craters);
  deleting `world_save/` resets it. Only sand-type ground deforms; tyres leave
  no marks on asphalt or grass.
* Clustered lights do not cast shadows (only the sun / moon does).
* Flight model: the aerodynamic data are estimates from public figures, not
  wind-tunnel tables, so handling is plausible rather than certified. Spins are
  modelled by the sections and inertia (no spin-tunnel data). Aircraft collide
  with voxels, terrain and water, but not with each other, with loose pieces /
  props, or with the player (no Jolt body yet); the player can walk through a
  parked aircraft. No AI aircraft yet (Phase 6). You cannot bail out in flight.
* The F-16 fly-by-wire can overshoot its 9 G limit by ~0.5 G in abrupt pulls,
  the B-52 under the mouse-aim instructor reaches ~2.8 G (limit 2.5) in hard
  turns without damage.
* Gamepad / joystick support was written against the XInput and winmm APIs but
  could not be tested with real devices here.
* Structural integrity follows connectivity like Teardown; there is no stress
  simulation for cantilevers that are still connected.
* Huge pieces start falling 0.5-1.5 s after the cut (built on a worker thread).
  A detached piece is one rigid body until impacts fracture it.
* Terrain craters follow the 2 m height grid (no overhangs or tunnels).
* Charges stuck to a piece drop to the ground position if that piece is
  rebuilt by a fracture.
* Far LOD buildings show their undamaged shape once their area unloads.
* Missions, money, bots, BM-21, ICBM, AK/RPG and the Humvee are ported in Phase 6.
* Health exists now (damage from explosions, falls over ~7 m, heavy debris,
  drowning after 20 s under water, fire); God Mode in the Debug tab disables it.

## 8. Verify the world

```bat
build\Release\worldcheck.exe world --topdown world\top.ppm
```
Prints counts, POIs, material/mass breakdown and decode speed, re-computes every
checksum, and ends with `RESULT: OK`.


---

## Phase 6 — Asset Pipeline, Dual Modes (Sandbox & Company), Vehicles, BM-21 Grad, ICBM & Tactical AI

### Two Play Modes (Main Menu)
- **Play Sandbox (All Unlocked)**: Teardown-style free play. Infinite budget, every vehicle, BM-21 Grad, B-52H, ICBM Silo, and max Tier-4 upgrades unlocked immediately.
- **Play Company (Contracts)**: Upgraded demolition & tactical contracting career with 7 contract types (Demolition, Hostage Rescue, Convoy Interception, BM-21 Artillery Strike, B-52 Bombing Run, ICBM Strategic Strike, Timed/Stealth), 6 upgrade tracks (4 tiers each), chain-demolition combo multiplier, commander radio callouts, and persistent `world_save/profile.sav` (separate from `world_save/sand/`).

### Phase 6 Controls
- `F1`: Open/close **HQ Terminal** (Contracts Board + Upgrades & Unlocks).
- `F`: Enter/exit nearest **Vehicle** (Humvee, BM-21 Grad, Yukon, Savana, Police Boat) or **Aircraft** (P-51D, F-16C, B-52H).
- `WASD` + `Shift` (Turbo) + `Space` (Handbrake): Drive ground/water vehicles; inside **BM-21 Grad**, `LMB` fires 40-rocket ballistic salvo and `R` reloads.
- `B`: Lock **ICBM** target at crosshair; press `B` again to authorize 3.5 s countdown & ballistic strike.
- `F6`: Toggle **Photo Mode / Free Camera** (`WASD` + `Space`/`Ctrl` + mouse look).
- `F7`: Toggle **Manual Slow-Motion** (`0.28x`); automatic slow-motion on massive blasts/ICBM is configurable in Settings > Gameplay.
- `F9`: Toggle **Hide HUD**.

### Custom 3D Model Asset Pipeline (`tools/assetpack/` & `pack_models.bat`)
1. Copy your raw `.glb` files into `ArchGame/assets_src/models/` (never shipped in release zips).
2. Edit `ArchGame/assets_src/models/manifest.json` if you want to override scales, forward axes, or fill in `author`/`source`/`license` for `CREDITS.txt` (no recompilation needed).
3. Double-click `pack_models.bat` (or run it in CMD). It automatically skips trees/palms and map buildings (to preserve destructible voxel structures), builds 3-level LODs + simplified compound-box collision proxies + part tags, packs into `data/models.pak` with zlib compression, CRC32 checksums, and light XOR keystream obfuscation, and writes a text report to `ArchGame/build_reports/assetpack_report.txt`.
4. **Honesty note on obfuscation & renaming**: Original filenames, node names, animation names, and author metadata are stripped and replaced with opaque salted hashes (the private mapping is stored only in `build_reports/id_map.txt`, which is excluded from release builds). This deters casual ripping only — anyone with a debugger or GPU frame capture can still extract rendered geometry.
5. **Graceful fallback**: If `data/models.pak` or any role is missing, the game falls back cleanly to built-in procedural meshes and logs it to `archgame.log`.

### Quality & Performance Notes (Low Preset Default)
- **Low** remains the default preset and never auto-upgrades. All Phase 6 systems scale with the quality preset: traffic cap (`4` on Low -> `24` on Ultra), bot cap (`12` on Low -> `48` on Ultra), and LOD distance bias (`0.5x` on Low).
- On a weak PC with no dedicated GPU (previously ~7–10 FPS), expect roughly similar frame rates (~6–9 FPS) on Low when vehicles/bots are active, with brief dips during massive ICBM/BM-21 voxel collapses.
- **What could not be tested in our Linux build environment**: Live Direct3D 11 GPU rendering, window creation, audio device output, and real-time FPS on Windows hardware. All simulation, physics, flight, sand, asset pak, campaign, vehicle, and bot logic were verified headlessly (`phase6test`, `flighttest`, `sandtest`), and `archgame.exe` was cross-compiled cleanly with zero external MinGW DLL dependencies.

### Phase 6 Fix Pass — Controls, BM-21 Artillery, Tactical Map & Settings
- **Vehicle Controls (Fixed Forward = -Z)**: `W` accelerates forward, `S` brakes/reverses, `A`/`D` steers left/right with rolling & front-steering articulated wheels and suspension bounce.
- **BM-21 Grad MLRS Controls**:
  - `Mouse` or `Arrow Keys` (`Left`/`Right`/`Up`/`Down`): Rotate 360° turntable and elevate 40-tube launcher pack (`1°–55°`).
  - `V` or `RMB`: Cycle fire modes — **SINGLE (1)**, **BURST (6)**, **FULL SALVO (40)** (~0.5 s ripple, ~20 s full salvo).
  - `LMB`: Fire selected mode (40 visible rockets slide out of tubes and empty tubes refill progressively on `R` reload).
  - **Live Trajectory Preview**: Glowing ballistic arc + ground landing dispersion circle + HUD readout of Range (m), Flight Time (s), Dispersion (±m), Elevation/Azimuth, and Out-of-Range warning.
- **Full-Screen 8 km Tactical Strike Map (`M` or `B`)**:
  - Pan (`Pan N/S/W/E`), Zoom (`Zoom +/-`), Left-Click to set Target Marker.
  - Shared by **BM-21 Grad Strike** (computes exact ballistic firing solution & warns if outside `120–4200 m`), **B-52H Bombing Run**, and **ICBM Strategic Strike**.
- **New Settings**:
  - `Settings > Gameplay > Ambient Traffic (Exp)`: **OFF by default** (removes unwanted moving AI cars; parked city prop cars and enemy bots on foot remain).
  - `Settings > Gameplay > BM-21 Reload`: Configurable `2–30 s` (default `4 s`).
  - `Settings > Debug > Show Wheel Axes`: Displays wheel centers, radii, front/rear classification, and vehicle forward nose vector.
- **Explosion Yield Table**: RPG-7 (`2.3 m / 1.15`) < BM-21 Grad (`4.6 m / 1.65`, reduced 50%) < MK-82 (`7.5 m / 3.20`) < ICBM (`22.0 m / 6.50` + 4 rings, bounded crater depth `<= 6.5 m` with solid terrain base protection).

### Phase 6 Fix Pass 2 — Exact ArchGame_Ultra Articulation, Colliders, Realistic ICBM & Teardown VFX
- **Exact BM-21 & Humvee GLB Articulation (`ModelPak v3`)**: `pack_models.bat` now ports `ArchGame_Ultra.cpp`'s exact BM-21 node-index splitter (6 wheels, rotating turntable, 40-tube pod, exact pivots) AND topological 40-tube cylinder extraction (`tubeFront/Rear/Dir[40]`) so rockets sit inside your real steel tubes with sub-millimeter precision. Boats/yachts are excluded from the GLB pipeline (default world boats only).
- **180° Rocket Orientation & LMB/Space Salvo Stop**: `ordnance_rocket_122` is oriented forward along `-Z` (nose leads velocity) and pressing `LMB` or `Space` while a BM-21 salvo is active stops firing immediately.
- **Solid Jolt Physics Colliders**: All vehicles and the ICBM now have active Jolt kinematic colliders (no longer ghosts).
- **ICBM Overhaul**: Detonates on the **very first solid object** (skyscraper, voxel, or terrain), uses a smooth gradual multi-stage ballistic velocity profile (zero sudden speed jump), and plays a synthesized heavy multi-stage orbital booster thunder (`SND_ICBM_LAUNCH`), while BM-21 uses `SND_GRAD_LAUNCH`.
- **B-52H Runway Clearance**: Cooked `aircraft_b52h` aligns its bottom cleanly to `-2.76 m` (`b52h.acf` gear height) so the B-52 sits ON the asphalt runway rather than sinking into it.
- **Teardown Explosion VFX (`Settings > Gameplay`, ON by default)**: Dense volumetric fireballs, towering dark soot plumes, ground shockwave dust rings, and hot embers (toggle OFF for lighter classic VFX).


## Phase 7: Structural Realism

Buildings now use a **game-grade load-bearing structural model** (`src/destruction/StructuralGraph.h/.cpp`) built lazily on worker threads the first time a building takes structural damage (never at city load).

### How It Works
- **Lazy Structure Graph**: Load-bearing voxels (`concrete`, `reinforced_concrete`, `brick`, `steel`, `wood`, `stone`, `foundation`, `metal_sheet`) are grouped into columns, wall segments, slabs, beams, and roofs connected by voxel face contact-area edges. Non-structural materials (`glass`, `plaster`, partitions, cladding, roof tiles, furniture) contribute dead weight to their supporting floor.
- **Top-Down Load Propagation & Live Loads**: Loads propagate floor-by-floor top-down over 3 relaxation iterations proportional to contact area. Resting debris bodies and parked/slow vehicles feed extra weight via `StructuralManager::addLiveLoad()`.
- **Pre-Failure Buildup (0.3–2.0 s)**: Overloaded (`SF < 1`), unsupported, or over-spanned elements enter a `PreFailing` phase with low-pitch structural creaks (`FxType::Creak`), falling dust/pebbles, and light camera shake near the player before detaching through the existing `VoxelBody` pipeline.
- **Pancake Collapse**: Falling dynamic bodies hitting a static slab compare impact energy against the slab's punching/bending capacity; if exceeded, the slab fails immediately and joins the cascading mass floor-by-floor.
- **Toppling & Bending Fracture**: Undercutting one side of a tall structure shifts the upper center of mass outside the remaining support footprint, detaching the upper block with tipping angular velocity; as it tilts, bending moments at weak floor joints snap it into smaller pieces.
- **Weak-Joint Fracture Graph**: Large detached bodies receive internal weak joints (floor slabs and facade seams) so glass shatters first, facade cladding peels, and high-impulse impacts split pieces along structural seams.
- **Silent Reload & Persistence**: Edited regions reloaded from `editStore_` re-evaluate silently without triggering a delayed second collapse spectacle. Existing `world/`, `settings.ini`, `profile.sav`, and `world_save/` remain backward compatible (no city regeneration required).

### Settings & Debug Structure View
- **`Settings > Gameplay > Structural Realism`**: `Off` (connectivity-only fallback), `Low` (**default** on Low preset — coarser graph, 1.5 ms/frame solver budget, max 2 simultaneous failures), `Medium` (3.0 ms, max 4), `High` (5.0 ms, max 8).
- **`F5` / `Settings > Debug > Structure View`**: Colors structural elements of the aimed building (within 120 m) from green (safe) to yellow/orange/flashing red (overloaded/pre-failing), draws downward load-path edges in cyan, and shows building mass, element count, failing count, and minimum safety factor on the HUD.

### Known Approximations & Limitations
- **Game-grade load paths**: Uses top-down contact-area load distribution rather than finite-element stiffness matrices (no lateral wind/seismic shear or torsional coupling).
- **As-built engineered span calibration**: Undamaged long-span roofs/hangars/bridges/piers calibrate their baseline span capacity so all 13 `citygen` archetypes stand undamaged with `SF >= 1.5` without modifying city geometry; removing their supporting columns/walls still triggers collapse.
- **Fire-weakens-steel**: Not implemented in Phase 7 (optional feature skipped; fire spread and wood burnout work as before).
- **Body cap**: On `Low`, simultaneous dynamic bodies stay strictly capped at 40 (excess small fragments convert directly to dust/debris).

---

## Phase 7 Fix Pass — Real-Time Timing, Energy-Budget Crushing & Effects Controls

### 1. Simulation Timing (`Settings > Gameplay > Simulation Timing`)
- **`Real-time` (default)**: Keeps game time equal to wall-clock time (`~100%`) even at 6–9 FPS on integrated GPUs. Instead of capping at 4 fixed `1/60 s` steps (`0.0667 s`/frame, which ran at ~40–60% slow motion at 6–9 FPS), the simulation dynamically scales its fixed step up to `1/20 s` (`0.05 s`, max 5 steps = `0.25 s` per frame, covering down to 4 FPS) and increases Jolt collision sub-steps (`1` at `<= 1/55 s`, `2` at `<= 1/32 s`, `3` above `1/32 s`) while bounding per-frame destruction/structural work to prevent any spiral of death.
- **`Accuracy`**: Preserves the previous fixed `1/60 s` (max 4 steps/frame) behavior for maximum contact precision on fast PCs (runs in slow motion below 15 FPS).
- **F3 Overlay**: Now displays `sim speed %` (`simulated time / real time`) and the active physics step size in milliseconds.
- **Honest Accuracy Trade-Off**: At 6–9 FPS in `Real-time` mode, each physics tick spans `~50 ms` instead of `16.7 ms`. Even with 3 Jolt collision sub-steps, fast small fragments can exhibit slightly softer bounce restitution and marginally looser resting stack settling than at 60 Hz, though tunnelling, NaNs, and body-cap violations remain prevented (verified headlessly at 6, 9, 15, 30, and 60 FPS).

### 2. Auto Slow-Mo Default OFF
- `Settings > Gameplay > Auto Slow-Mo` now defaults to **OFF** (`auto_slowmo = 0`) for new installs or configs missing the key, so large explosions (`radius >= 12 m`) no longer unexpectedly slow the game down.
- Existing `settings.ini` files that already contain `auto_slowmo = 1` keep their saved setting, and the option remains toggleable in `Settings > Gameplay` (manual slow-motion on `F7` is unchanged).

### 3. Energy-Budget Crushing (Heavy Masses vs. Static Structures)
- Heavy moving voxel bodies (`>= 50 t`, such as a falling upper tower section) no longer stop on top of small buildings or get throttled by the old `3 m` carve cap and `0.12 s` cooldown.
- On contact with static voxels, the solver computes available energy (`0.5 * m * v_n^2` along the contact normal plus gravitational potential work `m * g * dz` over the contact depth for heavy bodies) and spends it crushing static voxels ordered **from the contact surface inward** until the budget is spent or the contact region is cleared.
- Energy actually spent is deducted from the mover's normal velocity via momentum/energy conservation, so a 14,000 t tower top smashes straight through a small house to the ground while a 20 t block is stopped on the roof.
- Per-frame crushing work is bounded by the `Destruction Quality` budget and a body-level time slice (`1.5–4.5 ms`), with synchronous collider updates on crushed chunks (`rebuildSync`) so heavy bodies do not hover on stale async roof colliders. `StructuralManager::evaluateSlabImpact()` uses the same per-material crush energy values.

#### Per-Material Crush Energy Table (25 cm voxel = `0.015625 m³`)

| Material | Crush Energy (`MJ/m³`) | Energy per Voxel (`kJ`) | Notes |
|---|---:|---:|---|
| Glass | `0.12` | `1.9` | Shatters immediately |
| Plaster | `0.45` | `7.0` | Non-structural interior/cladding |
| Soil | `0.55` | `8.6` | Soft earth / fill |
| Roof Tile | `0.80` | `12.5` | Light roofing |
| Wood | `1.20` | `18.8` | Timber framing & floors |
| Metal Sheet | `1.40` | `21.9` | Corrugated siding / roof panels |
| Brick | `2.60` | `40.6` | Unreinforced masonry |
| Asphalt | `3.20` | `50.0` | Road pavement |
| Stone | `4.20` | `65.6` | Cut stone masonry |
| Concrete | `4.50` | `70.3` | Standard poured concrete |
| Reinforced Concrete | `8.50` | `132.8` | Rebar-reinforced slabs & columns |
| Steel | `16.00` | `250.0` | Structural steel beams & columns |
| Foundation | `25.00` | `390.6` | Deep foundation footings |

### 4. Effects Tab & Clean View (`F8`)
- Added a dedicated **`Settings > Effects`** tab containing:
  - **`Clean View (No Smoke, Dust, Fire, Sparks)`** master toggle (also bound to **`F8`**, listed in `Controls`, with an on-screen toggle hint). Pressing `F8` immediately clears active smoke, dust, fire, and spark particles without affecting physics.
  - **`Teardown Explosion VFX`** toggle (moved here from Gameplay; still ON by default).
  - **7 independent quality switches** (`Off / Low / Normal / High`, default **`Normal`**, saved in `settings.ini`):
    1. `Smoke`
    2. `Dust & Shockwaves`
    3. `Fire`
    4. `Sparks & Embers`
    5. `Debris Particles`
    6. `Dynamic Explosion Lights`
    7. `Screen Effects` (blast flash & vignette)
- Setting any switch to **`Off`** skips spawning completely (zero allocations, zero draw cost) and uses an isolated debris RNG so physics and destruction remain **bit-for-bit identical** regardless of visual effect settings.

### 5. Performance Estimate on Low (No Dedicated GPU, ~6–9 FPS)
- **Simulation Timing (`Real-time`)**: Keeps game speed at `~100%` instead of 40–60% slow motion at 6–9 FPS; adaptive `1/20 s` stepping with 3 collision sub-steps keeps CPU physics cost around `~2–4 ms/frame` on a 2-thread CPU, and heavy energy-budget crushing averages `~0.4–1.6 ms/frame` on Low (`40` body cap).
- **Clean View (`F8`) / Effects Off**: On integrated GPUs with 32 MB VRAM (e.g. Intel HD Graphics), full-screen alpha-blended smoke/dust/fire quads are a major fill-rate bottleneck during collapses; toggling `F8` (`Clean View`) or turning `Smoke` / `Dust & Shockwaves` / `Dynamic Explosion Lights` to `Off` removes that particle overdraw completely while keeping full voxel collapse physics intact.

---

## Phase 8 — Map System, Two New Maps & Teardown-Style Objectives

### 1. Included Maps & Disk Sizes

All maps live under `maps/<map_id>/` and are pre-generated in the release archive (players do **not** need Python). The existing 8 km city is automatically registered as `maps/coastal_city` via a backward-compatible `world/` shim—no city regeneration is required.

| Map ID | Display Name | Size | Water | Structures | Solid Voxels | Disk Size | Objectives |
|---|---|---:|---|---:|---:|---:|---|
| `coastal_city` | Coastal City | 8.0 km | Ocean + Beach | 10,501 | 1,325.5 M | ~79 MB (`world/`) | 3 primary + 1 bonus |
| `desert_base` | Desert Military Base | 1.2 km | None (`has_water = false`) | 34 | 5.21 M | **0.59 MB** | 3 primary + 1 bonus |
| `oil_refinery` | Oil Refinery | 1.0 km | Coastal Jetty | 22 | 4.86 M | **0.35 MB** | 3 primary + 1 bonus |

- **Per-map saves**: Sand deformation, scatter state, and objective medal progress (`progress.ini`) are stored per map under `world_save/<map_id>/`. Existing `world_save/sand/` and `world_save/scatter.bin` files migrate automatically into `world_save/coastal_city/` on first launch, while `world_save/profile.sav` (Company money, XP, unlocks, contracts) remains global across all maps.

### 2. Two New Light Maps & Flammable Refinery Materials
- **Desert Military Base (`maps/desert_base`)**: Rolling sand dunes and dry wadis surrounding a flat military airbase with an 800 m asphalt runway, taxiways, 4 arched hangars, ATC tower, barracks, fuel depot, 3 reinforced ammo bunkers, radar dome, motor pool, 4 perimeter watchtowers, and an outlying supply village. Water rendering is skipped (`has_water = false`), desert sand deformation is active across the dunes, and vehicles & aircraft are available.
- **Oil Refinery (`maps/oil_refinery`)**: Compact coastal industrial complex featuring 3 steel distillation towers, a 10-tank farm (fixed-roof and floating-roof tanks filled with crude oil and refined fuel), elevated pipe racks connecting the tanks to the towers and loading docks, a tall flare stack, 2 pump houses, control building, and a coastal jetty extending over the water.
- **New Refinery Materials & Chain Explosions**: Added `crude_oil` (ID 20), `pipe_steel` (ID 21), and `flammable_fuel` (ID 22) without altering existing material IDs (`0..19`). Fire spreads rapidly along oil/fuel/pipe-rack voxels and triggers delayed **boil-over secondary explosions** (`15.5 m` blast radius, spatially rate-limited so frame time stays bounded) that cascade across neighboring tanks and integrate directly with Phase 7 Structural Realism collapses.

### 3. Teardown-Style Objectives, Alarm Phase & Medals
- **7 Objective Types** (all driven from `map.json`, zero hardcoded map logic):
  1. `destroy_target` — demolish a target structure/voxel volume (`target_pct` threshold)
  2. `destroy_tonnage` — demolish a cumulative tonnage target on the map
  3. `steal_extract` — interact with a target site (`E`) to grab the objective, triggering the **Alarm Phase** countdown (`alarm_seconds`), spawning preset-scaled guard waves (`Low`: 3, `Medium`: 5, `High`: 8), and requiring escape to the extraction point before the timer hits zero
  4. `reach_point` — reach a designated coordinate/extraction zone
  5. `protect_asset` — keep a protected structure intact above its integrity threshold
  6. `survive_timer` — survive for `duration_seconds`
  7. `clear_enemies` — eliminate enemy guards
- **Modes & Medals**: In **Company** mode, completing all primary objectives awards **Bronze** (complete), **Silver** (under `silver_seconds`), or **Gold** (under `gold_seconds` + optional bonus objective) plus Company money & XP. Failing the Alarm countdown fails the run in Company mode. In **Sandbox** mode, objectives are optional and free play continues even after completion or alarm timeout.
- **UI**: Main Menu offers quick-play (`Play Sandbox`), **`Select Map...`** (Minecraft-style map cards with 24x24 top-down `preview.ppm` thumbnails, size, difficulty, disk size, objective count, and best medal, plus Sandbox/Company toggle), **`Mission Briefing`** before deployment, per-map loading screen tips, live Objective HUD + flashing red **ALARM** banner, 3D projected `[OBJ]`/`[EXIT]` world markers, and a per-map Tactical Map (`M`) scaled to `size_meters`.

### 4. Adding a Custom Map (Developer Guide)
1. Create a folder `maps/<your_map_id>/` containing a `map.json` (see `maps/desert_base/map.json` for a complete template) and a `preview.ppm` (binary `P6` PPM, e.g. `24x24`).
2. Either generate voxel/terrain/building binaries using the shared Python library in `tools/mapgen/common.py` (see `tools/mapgen/desert_base.py` or `tools/mapgen/oil_refinery.py`) or point `"data_dir"` at an existing world directory:
   ```bash
   python3 tools/mapgen/desert_base.py maps/desert_base
   python3 tools/mapgen/oil_refinery.py maps/oil_refinery
   ```
3. Validate the generated geometry and map schema headlessly:
   ```bash
   build/linux/worldcheck maps/<your_map_id>
   build/linux/phase8test maps world
   ```
4. Drop the folder into `maps/` next to `archgame.exe`—the game discovers it automatically on launch (invalid `map.json` files are skipped with a clear error message in `archgame.log`).

### 5. Performance Estimate on Low (No Dedicated GPU, ~6–9 FPS Baseline)
- **Coastal City (8 km)**: Unchanged from Phase 7 Fix Pass (~6–9 FPS on Intel HD Graphics, `~100%` real-time simulation speed).
- **Desert Military Base (1.2 km, `has_water = false`)**: **Significantly lighter** than Coastal City—only 34 buildings (5.2 M total voxels vs. 1,325 M) and the entire ocean FFT/clipmap pass is skipped when `has_water = false`. Expect noticeably higher FPS (~12–18 FPS estimated on integrated GPU on Low) and near-instant loading (`< 0.5 s`).
- **Oil Refinery (1.0 km)**: Only 22 structures (4.9 M total voxels); lighter geometry than Coastal City, though multi-tank chain explosions temporarily raise particle/fire overdraw—pressing **`F8` (Clean View)** removes smoke/fire overdraw while keeping full chain-explosion and structural collapse physics.

---

## Phase 9: Interiors and Furniture

### 1. Overview & Architecture
- **100% C++ Runtime (No Python Required by Players)**: Room detection, virtual open-plan subdivision, and deterministic room furnishing run natively in C++ (`src/game/Interiors.h/.cpp`) driven by `data/furniture/runtime_catalog.json` (222 asset types, 666 variants at `12.5 cm` voxels, 23 room recipes) and ACPR binary templates (`data/furniture/furniture_ext.props.bin` default; automatic fallback to `furniture_base.props.bin` with `mass_scale_for_base` if extended materials are absent).
- **Zero Material/Palette Collisions**: Furniture materials use IDs `23..33` (`wood_panel..plastic_thin`) and palette slots `221..255` (`255 = mirror` using `MAT_GLASS`), leaving Phase 8 materials (`20..22`) and palette `0..220` byte-identical. `materials.bin` v1 and v2 both load cleanly without regenerating the 8 km city.
- **All Three Maps Furnished**: Works lazily across `coastal_city`, `desert_base` (barracks, hangars, control/warehouse), and `oil_refinery` (control building, workshops, warehouses).
- **Destruction, Fire, Phase 7 Live Load, Lighting & Interaction**:
  - Explosions, bullets, hammer strikes, and floor support loss convert furniture into Jolt `VoxelBody` pieces (capped per quality tier; excess shatters directly into voxel debris so collapsing towers never spiral).
  - Flammable furniture (`wood_panel`, `foam_cushion`, `leather`, `paper_books`, `cardboard`, `textile_thin`) ignites, emits flames/smoke, spreads fire to nearby furniture and walls, and burns out.
  - Furniture mass feeds Phase 7 `StructuralManager::addLiveLoad()`, preserving the **13/13 undamaged stability certificate (`worst minSF = 3.64 >= 1.50`)**.
  - Emissive lamps, ceiling lights, and TVs emit clustered point lights capped to `Light Quality`.
  - Press **`E`** near an interior door to open/close it, or near light furniture (`<= 90 kg`) to push it. Enemy bots in `Cover` state also use nearby sturdy furniture for cover.
  - Sparse per-map persistence (`world_save/<map_id>/interiors.bin`, `ACIN` v1) saves only destroyed/moved items; untouched rooms regenerate identically from seed.

### 2. Interior Detail & Interior Walls Settings (Gameplay Tab)
| Interior Detail | Default Preset | Stream Radius | Floor Window | Cap / Building | Dyn Body Cap | Interior Lights | Density & Culling | Measured Max Update (Linux CPU) |
|---|---|---|---|---|---|---|---|---|
| **Off** | — | `0 m` | `0` | `0` | `0` | `0` | Disabled (0 CPU/RAM/VRAM) | `0.00 ms` |
| **Low** | **Low (Default)** | `58 m` | `±1` floor | `48` items | `12` bodies | `8` lights | `0.55` density (rugs/mats culled first) | `2.2–5.6 ms` (first floor stream) |
| **Medium** | Medium | `72 m` | `±1` floor | `96` items | `24` bodies | `20` lights | `0.80` density | `~6–12 ms` (first floor stream) |
| **High** | High / Ultra | `84 m` | `±2` floors | `180` items | `48` bodies | `36` lights | `1.00` density (all rugs & decor) | `~10–16 ms` (first floor stream) |

- **`Interior Walls`** (default **Off**): When **On**, lazily builds thin non-load-bearing `MAT_PLASTER` partition walls with 1.0 m doorways along virtual room boundaries inside large open-plan floors.

### 3. Adding a New Furniture Asset (Developer Guide)
1. Add your 12.5 cm voxel asset builder under `tools/furniturepack/` (see `FURNITURE_PACK_README.md` and `docs/furniture_pack/`).
2. Rebuild and validate the pack + export the runtime catalog:
   ```bash
   python3 tools/furniturepack/build_all.py
   python3 tools/furniturepack/presets.py
   python3 tools/furniturepack/validate_pack.py --quick
   python3 tools/furniturepack/export_runtime.py
   ```
3. Copy `furniture_ext.props.bin`, `furniture_base.props.bin`, and `runtime_catalog.json` into `data/furniture/` and verify with `build/linux/phase9test`.

### 4. Low-Spec Performance Estimate (No Dedicated GPU, ~6–9 FPS Baseline)
- On **Low** (`Interior Detail = Low`, `Interior Walls = Off`), furniture streams at most 1 floor per frame within `58 m`, culls rugs/mats first, reuses the existing instanced voxel shader, and uploads only meshed templates actually seen near the player. Steady-state CPU overhead is `< 0.5 ms/frame` once nearby floors are streamed, with a brief `~2–6 ms` spike when entering a new unfurnished building; GPU impact is small (`<= 48` low-poly instanced meshes per building, `<= 8` point lights). Setting **Interior Detail = Off** restores exact pre-Phase 9 cost (`0` items, `0` work).

---

## Phase 10: Weather, Lightning, Main Menu and HUD

### Weather (`src/game/WeatherSystem.*`, `src/game/WeatherGame.cpp`)
- Natural cycle with random durations: clear -> overcast -> drizzle -> thunderstorm -> clearing. Settings > Gameplay > Dynamic Weather turns it off (the map's fixed cloud cover stays).
- **F2** (rebindable, Settings > Controls) brings a violent thunderstorm in about 2 s (~75 mm/h); press again and it clears gradually over a couple of minutes. **F10** cycles rain off / light / heavy. Console: `/storm`, `/rain`, `/rain light`, `/rain off`, `/weather clear`, `/lightning`.
- Rain feeds the water simulation (`WaterSim::setRainIntensity`), so streets collect water in a downpour.
- Storm look: dense dark steel-grey clouds, dimmed sun, cold storm ambient, storm fog, gusty wind.
- Rain: world-fixed wind-driven streaks (near layer + far rain sheets), splashes and ripple rings on the ground, and no rain under roofs (a top-down rain-occlusion depth map around the camera).
- Wet world: `gWetness` darkens porous materials (concrete, brick, asphalt, wood), painted surfaces less, metal and glass not at all (class in palette bits 4-5); soft-edged procedural puddles with animated raindrop ripples; screen-space reflections with Fresnel on High / Ultra (24 / 40 steps), a cheap sky / sun reflection on Low / Medium.
- Lightning: jagged branching 3D bolts (midpoint displacement, 4-7 branches) striking tall roofs or the ground; 2-3 flash pulses within 0.15-0.35 s; the flash becomes the shadow-casting key light for that moment. A strike breaks a ~2 m patch of a roof (or leaves a pit in the ground), throws sparks and smoke and can set flammable material alight.
- Sound: open-air rain loop and a drumming under-roof loop crossfaded by shelter; thunder arrives distance / 343 m/s after the flash: a sharp crack plus camera shake within ~320 m, a long deep roll further away.
- Rain on the lens (Settings > Effects, never under a roof).
- Weather Quality (Settings > Video) scales the rain density, splash grid, occlusion map and reflections; Low stays the default.

### Main menu
- Palette #141619 / #1C1F24 / #252A30, 1 px #343A42 lines, accent #E85D04 (hover #F48C06), text #F1F3F5 / #A0A8B0; antialiased Anonymous Pro Bold UI font.
- A left column (under 30 % of the width) with ARCHGAME, an orange rule and the tagline, then PLAY / SANDBOX / MAPS / SETTINGS / QUIT; the rest of the screen is the scene.
- Cinematic showcase behind it, with **no vehicles of any kind** (cars, buses, boats and aircraft are hidden while the menu is up): a wet street of towers in a thunderstorm, a slow-motion staged collapse at golden hour (undone afterwards; buildings the player damaged are never used), the coast at sunset (maps with water) and an aerial view of the skyline, with fades and slow camera moves. Lightning and rain behind the menu are light and sound only: nothing is damaged, no water is added, and the world you play is exactly the one you left.

### HUD
- Minimal: a compact 1-7 tool bar with the selected slot in orange, a thin health line, a clean DEMOLISHED counter, the objectives panel on the right (J folds it), notifications above the tool bar that fade out, banners that never run under the right-hand column.
- **F3 Engineering Telemetry**: per-system timings (render CPU, Jolt, destruction, streaming, water sim, voxel fluid, weather, interiors), voxels / bodies / particles; weather state, mm/h, wetness, wind, last strike distance; position, altitude, movement mode, water depth under the cursor.
- Quiet FPS counter only when Settings > Video > Show FPS is on (default off).

### Tests (`weathertest world`, all PASSED)
- 8 simulated hours: clear 56 %, overcast 19 %, drizzle 9 %, storm 4 %, clearing 13 %; 41 transitions, 2 storms, 46 strikes; deterministic per seed.
- F2: storm >= 85 % after 2.05 s (75 mm/h); second press: rain 1.00 -> 0.95 after 1 s -> 0.003 after 120 s.
- Wetness 0.92 after 60 s of heavy rain, puddles 1.00 after 4 min; still 0.93 a minute after the rain, 0.00 after 20 min.
- Bolt: 864 segments (256 stem, 608 branch), cloud base 1317 m to the ground, 3 flash pulses ending at 0.170 s.
- Thunder: 150 m -> 0.437 s (crack), 1200 m -> 3.499 s (roll), exactly silent before.
- Real game: F2 through the key binding -> storm 0.96 / rain 0.99, water simulation rain 0.99; water around the player 0 -> 612 m3 in 30 s; a strike on a 20 m building removed 86 voxels and set a wooden deck on fire.
- Menu: vehicles hidden, 0 vehicle props drawn, all 4 shots shown, staged demolition undone (0 edited chunks before and after), no rain fed to the water simulation.
- Bindings: F2 storm, F12 screenshot, an old settings.ini with the screenshot on F2 is migrated.

`tools/uipreview` + `tools/uipreview/render.py` dump the real UI vertex lists headless and rasterise them to PNG (layout check without a GPU).

### Limitations
- Built and tested headless (no GPU, Wine unavailable here): shaders pass the vkd3d (fxc-compatible) check and the UI was checked from rendered vertex dumps, but the 3D look of rain, reflections and lightning has not been seen on a real GPU yet.
- Screen-space reflections only reflect what is on screen (no off-screen geometry), as in any SSR.

---

## Phase 11: Engineering & Production Overhaul

Low stays the default preset; every heavy feature below scales with Low / Medium / High / Ultra.

### 1. Sunshower (`src/game/WeatherSystem.*`)
- A new weather state: rain falling from a mostly clear sky (cloud cover <= 0.32, rain 0.47-0.63) with glints, golden wet streets and a rainbow. It turns up rarely in the natural cycle, and `/sunshower` forces it (again = stop).

### 2. Tutorial: the Proving Ground (`src/game/TutorialGame.cpp`, `tools/mapgen/proving_ground.py`)
- A hidden, procedurally generated 2 km map (`maps/proving_ground`, `"hidden": true`): never on the Map Select list, found by id only. Regenerate with `python3 tools/mapgen/proving_ground.py --out maps/proving_ground`.
- Stations: a movement yard (walls, ramp, block), three brick target houses, a demolition pavilion (a heavy two-storey block on three exposed columns - the yellow one carries half of it), a 7 x 7 m test pool with a red brick wall, a shore pad, and a 1.92 km airstrip with three aerial rings on one circuit.
- It runs on the first launch (`tutorialCompleted` in `world_save/profile.sav`), can be replayed from **Main Menu > TUTORIAL** and **Settings > Gameplay > Replay Tutorial**, and skipped from **Pause > Skip Tutorial**. Every replay starts from a pristine map (no water left in the pool).
- 12 stages, each validated by what the player actually did before the next one opens (all keys shown as currently bound):
  1. Movement: walk 15 m, jump, sprint. 2. Fly mode: toggle, rise 6 m, come down and land on foot.
  3. C4: place, change size, step back, detonate. 4. Rocket: a hit on the target house. 5. Rifle: three hits and a reload.
  6. Wrecking ball: hang it and smash something. 7. Car launcher. 8. Hammer: three blows.
  9. Load-bearing column: take out the yellow column - the structural model tips the ~1100 t block over its two west columns.
  10. Hose: high pressure, fill the pool past 0.45 m, blow the brick wall and watch it drain.
  11. Weather & commands: F2 storm, T console with `/sunshower` or `/clear water`, J objectives, F3 telemetry.
  12. Arcade flight: board the P-51 (take-off flaps set), take off, fly the three rings (60 m hoops on a circuit of 650 m turns an arcade fighter flies on mouse aim alone), throttle back - gear and landing flaps come down by themselves - land, stop and climb out.
- HUD: a top-centre panel in the identity colours (stage n / 12, a live checklist, "Esc: pause - Skip Tutorial"), a diamond marker with the distance on the current target, the rings drawn as circles (the next one in orange). Each completed stage shows a banner; the end shows PROVING GROUND COMPLETE, saves the profile and goes on to the maps in Company mode. Each stage starts on full health (it is a training ground).
- The menu's SANDBOX quick-play never drops the player onto the hidden map.

### 7. UI and rendering fixes
- The weather shader block (rain, splashes, lightning bolts, rain on the lens, rainbow) used the `LensIn` struct before declaring it: fxc / D3DCompile rejects that, so on Windows none of those passes would have compiled. All 53 entry points now pass the fxc-compatible check.
- Buttons and sliders step their label down a size when it would not fit (no more text running past a button), and the Controls status line stays inside the panel.
- During the tutorial the generic sandbox hints are held back; the lessons teach the keys one at a time.

### 3. Water and tsunami (`src/game/WaterSim.*`, `src/game/WaterGame.cpp`, `src/water/`)
- Two-way nesting of the 1 m local tsunami grid inside the 16 m city grid; physical buoyancy (a wooden beam floats at its 0.6 draft, concrete sinks, an air tank bobs high); currents that sweep and tumble floating bodies and push heavy ones; waves breaking on walls (spray, crash, instant breaks and progressive erosion); breached tanks pour out as waterfalls and drain; the player is swept by strong currents; water persists across save / load.
- Sea state follows the weather (calm sea: no phantom currents; storms: rough water that does not fling heavy bodies). Bodies in the water are kept awake while the water acts on them.

### 4. Key bindings (`src/core/Settings.*`, Settings > Controls)
- No two live actions share a key (on foot, driving, flying); every gameplay hotkey goes through the binding table (no literal key codes left); old settings.ini files migrate to layout version 2 keeping the player's choices. F11 is fullscreen only, N the tsunami, B the wheel brake in an aircraft, 7 the hose.

### 5. Structural destruction (`src/destruction/StructuralGraph.*`, `src/destruction/Destruction.*`)
- Rigid-diaphragm storey loads with the true weight above and the overturning moment of an eccentric load path; global stability checked from the highest compromised storey down: a **drop** (the supports of a storey gone) or a **topple** (the centre of mass outside the remaining support), announced by creaks and a groan 0.4-0.9 s before it goes.
- Topple: the block rotates on a hinge at its pivot, is released at 16-24 deg of lean (or a stall), and falls.
- Drop: a crush front works down storey by storey with an energy balance (slab punching + column plastic hinges) and momentum conserved; heavy slabs pancake (the punch cone pulverised, the rest of the bay carried down).
- Rubble comes to rest (whole-heap sleep, jam detection, damping), no floating islands (boundary seeding, a delayed integrity sweep), no jitter (10:1 contact mass-ratio limit, squeeze clamp), embedded small pieces become debris.
- Effects scale with the energy released: dust plumes (`dustSize`, `dustParticles`), a sustained ground rumble, creaks and groans throttled per building and city-wide (at most ~6 creaks a second, however many buildings strain at once).
- Baking resting rubble into the static world follows the island search's own anchoring rule for every connected part of the piece (an anchor cell, or static voxels a bounded flood proves anchored). A piece resting a hair above the voxels under it used to bake one cell clear of them, be found floating, drop, sleep and bake again - waking the heap each time and leaving crumbs in the air. Now the 7 s after a collapse comes to rest are completely still (0 voxels removed, 0 pieces, 0 bakes).
- Deterministic mode (`Simulation::setDeterministic`): background jobs run inline in submission order and the wall-clock work budgets are off (voxel budgets stay), for tests that compare two simulations bit for bit; the game keeps its frame-time budgets.

### 6. Arcade flight (`src/flight/Pilot.cpp`, `src/game/AircraftGame.cpp`)
- The default Arcade + Mouse Aim instructor takes off, flies level, turns onto the aim, pulls up and recovers without stalling, spinning or oscillating; A / D roll it into a 70 deg level turn.
- Landing: once the gear is down the descent follows the aim down to a real flare height (8 m for a fighter, scaling with mass to 30 m for a B-52) and then shallows to -0.5 deg at the wheels - a flare and a short float instead of a kilometre of it.
- Assists (Arcade + Mouse Aim only): the take-off flaps come up with the gear after the climb-out; on an approach (low, slow, descending, power back) the gear and landing flaps come down by themselves.

### 8. Tests (Phase 11; all 16 suites PASSED, Linux build)
```bash
build/linux/tutorialtest world        # the real game, driven only by keys, mouse and menu clicks, in a scratch dir
build/linux/collapsetest world        # CT_ONLY=ABCDE, CT_VERBOSE=1
build/linux/hydrotest world
build/linux/arcadeflighttest
build/linux/keybindtest src world
python3 tools/shadercheck/check.py <hlslc dir> .
```
- `tutorialtest`: 48 checks. The proving ground is hidden yet loads by id; `tutorialCompleted` round-trips; the first launch loads it by itself on the Low preset; all 12 stages are completed by doing what they ask (and each one waits while its task is unfinished): 3 rifle hits and a reload, the yellow column brings the 1085 t block down (1 of 3 supports failed, it topples), the pool filled to 0.50 m in 21 s and drained in 3 s after the brick wall is blown, the P-51 flies the three rings on mouse aim alone, the gear and landing flaps come down by themselves, it touches down on the runway and stops on it; the banner, the profile on disk, Company mode on the maps; a second launch goes to the main menu; Main Menu > Tutorial, Pause > Skip Tutorial and Settings > Gameplay > Replay Tutorial all work; Sandbox never opens the hidden map.
- `collapsetest` 40 checks, `hydrotest` 27, `arcadeflighttest` 132 (B-52 landing unchanged: sink 0.33 m/s, bounce 0.89 m), `structtest` 19/19 (test 11 bit-identical, also under full CPU load), `phase8test` 19/19, `phase9test` 29/29, `phase6test` 46, `watertest` 20, `flighttest` 30, `sandtest` 10; `destructiontest`, `gametest`, `worldcheck`, `weathertest`, `keybindtest` PASSED.
- Builds: Linux and Win64 (MinGW) with `-Wall -Wextra`: 0 warnings, 0 errors. `archgame.exe` imports only d3d11, KERNEL32, msvcrt, SHELL32, USER32, WINMM. Shaders: 53 entry points, 0 failures.

### Limitations
- Built and tested headless (no GPU, no Windows here): the UI was checked from rendered vertex dumps (`tools/uipreview`), shaders with the fxc-compatible compiler; the 3D look has not been seen on a real GPU.
- The tutorial's flight circuit swings out over the open sea beyond the 2 km map edge (the ocean renders to the horizon); the rings themselves are inside the map.


## Phase 12: SINK Branding, OOBE, UX Fixes & Material Detail (4 Texture Quality Tiers)

### 1. SINK Branding, OOBE & UX Polish
* **Official Branding**: Window title is `SINK`, the Windows executable and window icon embed `src/platform/sink.ico` via `src/platform/sink.rc`, and the official SINK wordmark (`src/ui/SinkLogo.h`) is rendered in the Main Menu, Loading screen, and OOBE.
* **First-Run Out-Of-Box Experience (`GameState::Oobe`)**: Pure black (`#000000`) canvas with white typography and warning-orange (`#E85D04`) accents before entering the Proving Ground tutorial:
  1. `"Hi."` -> `"We're getting everything ready for you."`
  2. `"Let's customize your experience"` — interactive rebinding of the 12 core controls (including Terminal `/`).
  3. `"Quick Controls Guide"` — 6 dark cards with orange keycap badges dynamically reflecting the user's bindings, leading straight into the Proving Ground tutorial.
  * Completion is saved in `profile.sav` (`oobeCompleted`) and can be replayed anytime via **Settings > Gameplay > Replay Setup (OOBE)**.
* **Terminal Key (`/`)**: Default command console key is `/` (`0xBF`) — never `(none)`. Older `settings.ini` files (v2 -> v3) migrate automatically, and duplicate leading `//` characters are stripped before command execution.
* **Pause Menu Tutorial Step Restart**: While in the Proving Ground tutorial, the Pause menu includes **Restart Step (X/12)** alongside **Skip Tutorial**, cleanly rebuilding the tutorial arena for destructive/vehicle stages and dropping the player back onto the current step.
* **Water Pool Wall Gap Fix (`src/water/VoxelFluid.cpp`)**: Wall-adjacent fluid surface vertices are pinned and tucked `0.24 m` into adjacent solid wall cells so water fills pools flush to the walls without a 1-voxel gap.
* **Rain White Sheet Fix (`src/game/WaterSim.cpp`)**: Removed elevation-based foam bias (`avgY - seaLevel_`) from `cornerFoam` and raised the thin-film threshold from `0.015 m` to `0.06 m` so elevated rain puddles stay clear/reflective rather than turning into an opaque white foam sheet, while preserving rain crater pooling physics.

### 2. Material Detail (`data/textures.pak`)
Voxel surfaces (buildings, walls, debris, props) and terrain (grass, dirt, rock, tarmac) now sample artist-authored PBR surface textures packed into `data/textures.pak` (18 materials x 4 variants x 4 quality tiers + 3 close-up detail maps). **Deformable sand and water shaders are untouched.**

| Texture Quality | Tile Res | Maps | GPU VRAM | Pak Size | Notes |
|---|---|---|---|---|---|
| **Off** | — | None | 0.00 MB | 0 MB | Flat voxel palette colours (zero texture fetches) |
| **Low** *(default)* | 16x16 | Albedo + Roughness (`map0`) | 0.09 MB | 0.03 MB | Single sample, Pixel filter recommended, minimal GPU cost |
| **Medium** | 32x32 | Albedo + Roughness (`map0`) | 0.37 MB | 0.13 MB | Sharper patterns, still single sample |
| **High** | 64x64 | `map0` + Tangent Normal + AO (`map1`) | 3.00 MB | 1.47 MB | Perturbed normals & crevice AO |
| **Ultra** | 128x128 | `map0` + `map1` + 3x 512px Close-up Detail | 16.00 MB | 7.09 MB (+detail) | Adds 4 cm micro-grain within 1.5 m (toggleable) |

* **Settings > Video**: `Texture Quality` (`Off / Low / Medium / High / Ultra`), `Texture Filter` (`Pixel / Smooth`), `Close-up Detail` (`On / Off`), and `Texture Fade` (`30–300 m`). Switching tiers at runtime releases the previous GPU `Texture2DArray` before uploading the new tier. If `data/textures.pak` is missing, the engine logs a warning and falls back cleanly to flat voxel colours.
* **F3 Engineering Telemetry**: Displays active texture tier, resident GPU VRAM (MB), filter mode, fade distance, or flat-colour fallback status.
* **Rebuilding `data/textures.pak`**:
  ```bash
  python3 tools/texturepack/pack_textures.py --src assets_src/textures --out data/textures.pak --report data/textures_report.txt
  ```
  To add a new material, drop its 4 variant albedo/normal/roughness/AO textures into `assets_src/textures/<material>/`, add a mapping entry in `tools/texturepack/pack_textures.py`, and re-run the packer.
* **Headless Verification**:
  ```bash
  ./build-linux/texturetest
  ./build-linux/keybindtest src maps/proving_ground
  ./build-linux/tutorialtest maps/proving_ground
  ```
* **Known Limits**: Source textures are packed as zlib-compressed RGBA8 in `data/textures.pak` (`10.40 MB`) and uploaded as uncompressed RGBA8 `Texture2DArray` slices (total `16.00 MB` at Ultra + Close-up Detail). Live D3D11 visual validation of the textured voxel/terrain shaders requires running `archgame.exe` on a Windows Direct3D 11 GPU.


---

## Recent Architecture & Combat Updates (Ray Dream DX12, MBSIN3 Audio, F-16C Systems)

### 1. Modular Runtime DLLs & Build Commands
The engine keeps `archgame.exe` compact by loading heavy optional subsystems as external DLLs alongside `archgame.exe`:
- **`sink_raydream.dll` (`src/raydream/`)**: DirectX 12 Ultimate Hardware Ray Tracing (DXR Tier 1.1, inline `RayQuery` in `RayDreamTrace.hlsl`).
  - **DXIL Shader Compile (SM 6.5)**:
    ```bash
    LD_LIBRARY_PATH="$HOME/dxc_linux/lib" "$HOME/dxc_linux/bin/dxc" -T cs_6_5 -E main -O3 -Fh src/raydream/RayDreamTraceDxil.h -Vn kRayDreamTraceDxil src/raydream/RayDreamTrace.hlsl
    ```
  - **DLL Cross-Compile (Win64)**:
    ```bash
    x86_64-w64-mingw32-g++-posix -O3 -DNDEBUG -std=gnu++17 -shared -Wall -Wextra -Wno-unknown-pragmas -Ithird_party/d3d12_headers -Isrc src/raydream/RayDreamDll.cpp -ld3d12 -ldxgi -luuid -static-libgcc -static-libstdc++ -s -o build-win64/sink_raydream.dll
    ```
  - **C ABI (`src/raydream/RayDreamApi.h`)**: `rdCheckSupport`, `rdCreate`, `rdDestroy`, `rdBindSharedTextures`, `rdSetPalette`, `rdUpdateChunk`, `rdRemoveChunk`, `rdClearWorld`, `rdTraceFrame`, `rdGetStats`.
- **`sink_aero.dll` (`src/aero/SinkAeroDll.cpp`, `src/flight/AeroBridge.h`)**: Optional JSBSim 6-DoF aerodynamics module used in Realistic/Simulator modes (`data/aero/aircraft/f16/f16.xml`).
- **Main Engine Build (Win64)**:
  ```bash
  cmake --build build-win64 --target archgame -j$(nproc)
  ```
- **Launcher Flags (`src/platform/Win32Main.cpp`)**: `--dx11` (Standard Renderer with SSGI denoiser) or `--dx12` / `--raydream` (DX12 Ultimate Ray Dream, auto-fallback to DX11 if DXR Tier 1.1 is absent).

### 2. Encrypted External Audio Packs (`MBSIN3`)
- Loader: `src/audio/Mbsin3Archive.h/.cpp` wired into `src/audio/Audio.cpp`.
- **`data/audio/f16_avionics.mbsin3`**: 18 tracks (F-16 Betty voice warnings, RWR tones, AIM-9M IR seeker growl & lock tone).
- **`data/audio/world_sfx.mbsin3`**: 10 tracks (`vulcan_loop`, `jet_loop`, `ab_loop`, `sonic_boom`, `aim9_launch`, `flare_pop`, `gbu_release`, `explosion_heavy`, `missile_explosion`, `thunder_real`).

### 3. F-16C Avionics, Weapons, Loadout Matrix & Flight Controls
- **Controls (War Thunder-aligned, zero conflicts)**:
  - `Space`: Active secondary weapon — on **AIM-9M**, 1st press arms IR Seeker, 2nd press (or when locked) launches; on **GBU-12**, drops laser-guided bomb.
  - `U` or `Tab`: Switch active secondary weapon (`AIM-9M` <-> `GBU-12`).
  - `E`: Deploy Countermeasure Flares / Chaff on jets (rudder yaw-right on `E` is suppressed on jets).
  - `L` (while parked on ground): Open/close bottom-docked **Secondary Weapons Matrix** with front-center hangar camera, 4 presets + `Custom Loadout` per-pylon cycling, live mass/drag/speed/climb deltas, and 3D under-wing missile/bomb sync (`Plane::pylonLive[4]` mapped via `kGbuIdx = {0, 2, 3, 1}`).
  - `H`: Airbrake (`ACT_AIRBRAKE`).
  - `V`: Camera toggle (`ACT_AIR_CAMERA`).
  - `X`: Flaps (`ACT_FLAPS`).
  - `F9`: Hide / Show Tutorial panel (`src/game/TutorialGame.cpp`).
- **Supersonic & High-G Visuals**:
  - `data/aircraft/f16c.acf`: `parasite_cda 0.112`, `max_q=108000` (enables Mach 1.0+ at sea level on full AB).
  - `Mach >= 0.98`: Plays `SND_SONIC_BOOM` + camera impulse + 3D translucent Prandtl-Glauert vapor cone (`P.vaporCone`) + velocity-matched `WaterMist` particles (`Particles::vaporCone`).
  - `G > 3.2` or `AoA > 8.5 deg`: Spawns over-wing & LEX volumetric condensation (`Particles::wingCloud`) + wingtip vortices (`Particles::wingtipVapor`) using `PType::Splash` (`WaterMist`) with `0.14 m` `softFade` in `src/render/Shaders.h`.
