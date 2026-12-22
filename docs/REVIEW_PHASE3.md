# Independent review of phase 3, and what was done about it

**The reviewer.** The order (Part N) asked for a "GPT-6.3 Astra subagent" if one was accessible. None is available in this environment. The review was done instead by a separate general-purpose Claude agent, which had not written the code. It was given only the commit (`8a9063f` against the phase-2 commit `b174b46`), the claims, and instructions to look for crashes in the real game, dev-content leaks, accounting and physics errors, sandbox escapes, vacuous tests and overstated documentation. It did not edit the repository. It built a small probe against the engine library to confirm the sandbox findings.

It reported 18 findings: 1 critical, 7 important, 7 minor, plus remarks on the tests and the documents. All were acted on; the fixes are in the commit after `8a9063f`.

| # | Finding (severity) | Response | Checked by |
|---|---|---|---|
| 1 | **Use after free:** `/clear`, `/reset` and the tutorial restarts replaced the simulation while doors and the elevator still held its physics bodies and smoke (critical; official build) | Fixed: `beginLoading` releases the mechanisms (and the particles' smoke pointer) before the old simulation goes | Compiled; the path itself (a running game) is not exercised by a headless test |
| 2 | Kinematic bodies (doors, car, counterweight) were moved once per rendered frame with the frame time, while Jolt steps at its own fixed rate: a car overshoots at high frame rates, and the player (who now takes the ground's vertical speed) jitters or is thrown by tumbling debris (important) | Fixed: doors and the elevator are stepped in the fixed physics step with that step's time. The player takes vertical ground speed only from kinematic carriers, clamped to 4 m/s. The test rig now steps them the same way. | E19 at 60, E20a at 144, E20b at 30 rendered fps: same ride, feet within 0.004 m of the car floor |
| 3 | Lua sandbox: `pcall` defeats the instruction budget; a script holding a table at the memory cap makes the next host-side allocation fail outside protected mode, a Lua panic that ends the process; `load`/`loadstring`/`string.dump` and bytecode from `scripts/` are accepted (important) | Fixed: past the budget every instruction fails; all host calls run inside `lua_cpcall`; after a memory error the state is collected and restarted if it stays full; `load`, `loadstring`, `string.dump`, `coroutine`, `gcinfo` removed; bytecode refused | L2 (pcall-wrapped endless loops stopped; loaders absent; bytecode refused; host survives a table kept at the cap) |
| 4 | Script answers used unchecked as array indices: a 1-based floor or NaN from a modded dispatcher wrote out of bounds (important) | Fixed: the floor must be an existing, called floor (else the native dispatcher); dwell clamped to 1-30 s | Code review; no test feeds a broken script |
| 5 | Doors are invisible to voxel-only systems (bullets, the hammer, bots' sight and shots, water), and hang in the air when their wall is gone (important; official) | Partly fixed: a door whose wall (jambs/lintel, sill) is gone falls as debris. **Not fixed:** bullets, the hammer, bots and water still pass through closed doors (documented) | DR10 |
| 6 | Pieces of a segment that split before release stayed kinematic and held their neighbours in the air (important) | Fixed: every body of the assembly becomes dynamic at release | Scenes rerun (test report) |
| 7 | Joint damage advanced by the collision sub-step though it is evaluated once per step: slower collapses on slow PCs; the document said "every sub-step" (important) | Fixed: damage and age advance by the whole step; document corrected | Scenes rerun; the 2-3 sub-step case is not separately tested |
| 8 | Elevator dead ends: a destroyed landing door left the controller waiting for ever; a fault between floors trapped the player; `reset` did not restore the brake and safety gear (important; Development build) | Fixed: a destroyed landing door is a fault; at a floor the doors are released, between floors the alarm brings a rescue run, or the roof hatch; `reset` restores the switches | E21, E22 |
| 9 | Car door box thinner than Jolt's default convex radius (assert / malformed shape) (minor) | Fixed (radius 0.01 m) | Compiled |
| 10 | Glass glints lost when the volumetric smoke is off (minor) | Fixed: the classic path still bursts into glints | Code review |
| 11 | Controller X with nothing targeted fell through to "clear charges" (minor) | Fixed: X acts only when the prompt shows something | Code review |
| 12 | `VoxelLedger::removedTotal` clamped an over-subtraction (minor) | Fixed: signed arithmetic everywhere in the books | Suite, scenes |
| 13 | Dev content in the official build: the elevator test script was embedded in both executables; the `/elevator` hint named the Lab; a developer document shipped in the official package (minor) | Fixed: the script is no longer built in (loaded from `scripts/` only, shipped only in the Development package); the official build answers "Unknown command"; the phase-3 developer documents ship only with the Development package | Packaging verification |
| 14 | `file(COPY_FILE ... ONLY_IF_DIFFERENT)` needs CMake 3.21 (minor) | Fixed: `configure_file(COPYONLY)` | Reconfigured |
| 15 | Colliders of chunks with static material removed when the release wait times out (minor) | **Not fixed**; documented | - |
| 16 | Assemblies never retired (log and contact cost grow) (minor) | Fixed: an assembly with no joint left for 10 s is retired | Scenes rerun |
| 17 | Weak tests: SP2 counted an enum; DR1 compared two numbers from the same vector; L2 missed pcall/coroutines/bytecode; P11a/b thresholds lowered; P11d relaxed; everything lock-step at 60 Hz | SP2 now sends every profile through the volume and checks its channel; DR1 also checks that every leaf voxel is gone from the world; L2 extended; E20 runs at 144 and 30 fps. The P11 thresholds stay as they are: the segmented collapse cuts a building into storey × bay segments, so a 100 k-voxel "largest piece" is no longer expected. The reason is given in the test. | - |
| 18 | Documents: "doors call only on interaction" (the prompt calls every frame); the Lua state size; the "never stuck" fallback claim | Corrected | - |

While fixing finding 17 (SP2), a real defect turned up. At LOW (1 m cells) a small smoke emission, about a cubic metre or less such as a pane of glass, could miss every cell centre and vanish. It now goes into the nearest open cell, and emissions entirely inside solid matter are counted (`emitDropped`).

The reviewer also listed what it checked and found correct:
- teardown order on map change and quit;
- constraints removed before bodies;
- the R8G8 smoke texture's row pitches against the packing;
- joint impulse and rope or traction signs;
- the door ledger bookings;
- the dev-edition gate;
- the interlocks;
- the Lua build excluding the stand-alone interpreter.
