# Phase 3 test report

The final runs come from the committed source after the review fixes (`docs/REVIEW_PHASE3.md`). The raw logs are in the delivery's `Evidence/Tests/`.

**Environment.** 2 vCPU (Xeon 2.3 GHz), no GPU, Linux. The Windows executables were cross-compiled and linked, and have not been run.

**Everything below is headless:** the game's own simulation classes, run by the test programs. Nothing was verified in the running Windows game or on a GPU. No gameplay recording exists.

## Summary

| Program | Result |
|---|---|
| `labtest` regression suite (P0-P16, phase 1-3 acceptance) | **33 / 33 PASS** (P11a-c: UNEXPLAINED 0) |
| `labtest` scenes S-A and S-M at MEDIUM | 2 / 2 PASS, UNEXPLAINED 0, no floating voxels |
| `labtest` scenes S-A and S-M at LOW | 2 / 2 PASS, UNEXPLAINED 0, no floating voxels |
| `labtest` scenes S-B, S-D, S-H, S-J at MEDIUM | 4 / 4 PASS |
| `mechtest` (Lua, smoke profiles, doors, elevator) | **38 / 38 PASS** |
| `shadercheck` (glslang HLSL front-end) | 63 / 63 standard, 53 / 53 Dev Test Mode variant |
| Windows cross-build (`archgame.exe`, `archgame_dev.exe`) | Built, 0 errors. **Not run.** |

## The order's tests, mapped

### Destruction D1-D7

| Test | Covered by | Result |
|---|---|---|
| D1 intact stability | P1a, P1b, P1c, P2 | Tower min SF 1.68; 61 structures stable; 10 idle minutes without a failure request |
| D2 single column | P3, S-B, P12a-d | 1 element of 5968 fails, local; members carry shear and joint strength; overload wears a member down over seconds |
| D3 foundation | S-A (MEDIUM and LOW), P11a | The building does not vanish: 99.7 % (MEDIUM) / 99.6 % (LOW) of what the cut left standing is in the world or in bodies at hand-over. It drops a storey (5.8 m/s at +1 s), then the segments fail joint by joint. The centre of mass falls from 39.5 m to 22.5 m by +15 s. |
| D4 asymmetric | S-M (MEDIUM and LOW) | Leans, topples and breaks into large pieces (preview sheets); 98.5 % / 98.6 % retained |
| D5 progressive collapse | S-D, P4, P8, P14 | S-D: 4812 of 5968 elements on 20 storeys, 384 impacts (399 MJ). P8: the falling block's 651 impacts (1791 MJ) removed 188 112 more voxels below. |
| D6 mass conservation | P11a-d, S-A, S-M | **UNEXPLAINED 0** in every scene at MEDIUM and at LOW, and in P11a-c. LOST 0. No floating voxels at the end. P11d shows the check can fail. |
| D7 debris collision | S-J, P8, P9 | 65 t block from 15 m: 12 impacts, 35 MJ summed, 4043 voxels removed; debris sleeps and wakes on a blast |

A repeated P11a run ended once at UNEXPLAINED -1756 (over-booked by 0.03 %) before the review fixes; the run is not deterministic. Every run after the fixes ended at 0. That alone does not prove the cause is gone (`KNOWN_ISSUES_AND_INCOMPLETE.md`).

### Smoke S1-S6

| Test | Covered by | Result |
|---|---|---|
| S1 room filling | P15a-f, P16a-c, S-H | Closed rooms hold 92-94 % of their smoke and nothing passes the walls |
| S2 wall breach | P15d-f, P16, S-H | After the real explosion opens the wall, 14 % of the smoke is outside at +12 s, 98 % of that on the blown wall's side, and 0.0000 inside the three intact walls |
| S3 buoyancy | P15 (hot smoke rises and leaves through the upper part of the hole) | Pass |
| S4 explosion smoke | S-F (phase 2; not rerun), P16 | - |
| S5 concrete dust | S-A, S-D (collapse dust emitters), SP1, SP2 | Collapse dust follows the mass that came down. Brick dust is red-brown and concrete grey; glass and plaster are fine powder. All six event profiles that have their own amount arrive in their own channel. |
| S6 GPU render pass | - | **Not done**: no Windows, no GPU, no FXC |

### Elevator E1-E8 and the door tests

| Test | mechtest | Result |
|---|---|---|
| E1 call | E19, E20 | "Call Elevator" prompt at the landing; [E] calls the car |
| E2 doors open | E03-E06 | Landing and car doors open at the floor, close after the dwell, re-open on an obstruction |
| E3 enter and exit | E19, E20a/b | The real player controller walks 3.21 m in, rides, and walks out at floor 10. Feet stay within 0.004 m of the car floor at 30, 60 and 144 rendered frames per second. |
| E4 floor selection | E19, E07 | "Select Floor 10" from the panel button under the crosshair; collective dispatch serves 3, 5 then 12 |
| E5 physical movement | E02, E03, E15 | Rope tensions 1.78-2.01 kN, sum 11.31 kN against a car weight of 11.28 kN. Trip to floor 10: levelled to 1.4 mm, peak 2.05 m/s and 1.00 m/s^2; car travel 32.499 m against sheave rim travel 32.485 m. Overloaded: the ropes slide over the braked sheave. |
| E6 cable failure | E08, E09, E10, E11 | One rope at full speed: the other five carry the car to its floor. One by one: mean tension per rope 2.73 / 3.38 / 4.17 / 5.48 / 8.25 / 17.21 kN for 6 down to 1 ropes, then free fall. All at once, with and without the safety gear. |
| E7 safety system | E09, E10, E12, E13, E14, E22 | The governor trips at 2.42-2.45 m/s, and the safety gear holds within 0.9 m (1.1 g peak, 50 ms average). Motor failure and power loss: stopped in 1.58 s and held. Emergency stop. Nobody stays trapped. |
| E8 shaft damage | E16, E17, E18, E21 | Rubble in the shaft stops the car. Machine floor gone: the machine falls, the ropes go slack and the safety gear holds. Smoke in the shaft is 8.15 with the landing door open against 0.00 closed. A blown landing door means out of service. |
| Doors | DR1-DR10 | Found, made doors and booked (no leaf voxel left in the world). Open and close with collision. Prompt follows the state. Stop on obstruction and re-open on the player. Smoke blocking, locks, roll-up, blast blow-off, falling with the wall, no prompt out of reach. |
| Lua | L1, L2 | 5 scripts, 63 KB, 0.30 µs per call; the sandbox holds (see review finding 3) |

## Performance (headless, this 2-core machine; not a game frame rate)

| Scene | Simulation step avg / p95 / max | Smoke solver avg / p95 / max | Collapse build on the worker |
|---|---|---|---|
| S-A MEDIUM | 10.1 / 16.9 / 258 ms | 14.1 / 75.6 / 85.7 ms | 1.4 s |
| S-M MEDIUM | 12.6 / 23.9 / 269 ms | 40.2 / 96.4 / 120 ms | 1.6 s |
| S-A LOW | 10.7 / 31.2 / 285 ms | 4.4 / 31.2 / 69.5 ms | 1.2 s |
| S-M LOW | 9.7 / 18.4 / 271 ms | 11.1 / 42.2 / 66.0 ms | 1.4 s |

The maximum simulation step (about 260-290 ms) is the frame in which the assembly is integrated into the physics. No frame-rate claim is made: rendering was not measured, and the old i3 / Intel HD target was not available.

## Not tested

- Anything in the running game or on a GPU (S6, recordings, the drawn prompt and HUD, the look of the elevator and doors).
- Scenes S-C, S-E, S-F, S-I, S-K and S-L were not rerun in phase 3 (they were run in phase 2).
- The collapse with 2-3 collision sub-steps (real-time mode on a slow PC).
- A deliberately broken dispatcher script.
