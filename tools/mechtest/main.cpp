// mechtest - headless tests of the interactive mechanisms on the Destruction Laboratory: real doors (DR1-DR9) and the traction
// elevator of the 20-storey tower (E01-E16), with the integration cases (debris in the shaft, shaft damage, smoke in the shaft).
// The game's own classes run here (DoorSystem, ElevatorSystem, ScriptHost with the shipped Lua scripts, the Simulation with its
// Jolt physics, voxel world and volumetric smoke); only the renderer and the player's input are absent.
//
// usage: mechtest <world_dir> [scripts_dir] [test filter, e.g. "E09"] [csv_dir]
// A CSV of the elevator's state over time is written for each elevator test (for the plots in the report).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include "core/Log.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "fx/Particles.h"
#include "fx/VolumeSmoke.h"
#include "game/Doors.h"
#include "game/Elevator.h"
#include "game/Player.h"
#include "game/Script.h"
#include "game/Simulation.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"
#include "../labtest/preview.h"

using namespace ag;

namespace {
int gFail = 0, gPass = 0;
std::string gFilter, gCsvDir;
void record(const char* id, const char* name, bool ok, const std::string& detail) {
    (ok ? gPass : gFail)++;
    std::printf("[%s] %-4s %-52s | %s\n", ok ? "PASS" : "FAIL", id, name, detail.c_str());
    std::fflush(stdout);
}
std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof(b), f, ap);
    va_end(ap);
    return b;
}
bool want(const char* id) { return gFilter.empty() || gFilter.find(id) != std::string::npos || std::string(id).find(gFilter) == 0; }

struct Rig {
    Settings settings;
    std::unique_ptr<Simulation> sim;
    std::unique_ptr<ScriptHost> scripts;
    std::unique_ptr<DoorSystem> doors;
    std::unique_ptr<ElevatorSystem> lift;
    const world::Building* tower = nullptr;
    Vec3 focus, feet;
    float t = 0;
    FILE* csv = nullptr;
    bool open(const std::string& worldDir, const std::string& scriptDir, bool withLift = true) {
        settings = Settings();
        settings.applyPreset(Preset::Medium);
        settings.video.renderDistance = 96;
        sim = std::make_unique<Simulation>(settings);
        std::string err;
        if (!sim->init(worldDir, err)) { std::fprintf(stderr, "cannot open world: %s\n", err.c_str()); return false; }
        sim->setDeterministic(true);
        sim->volumeSmoke().setEnabled(true);
        sim->volumeSmoke().setAutoDegrade(false);
        scripts = std::make_unique<ScriptHost>();
        scripts->onLog = [](const std::string& m) { logf("script: %s", m.c_str()); };
        scripts->init(scriptDir);
        doors = std::make_unique<DoorSystem>(sim->voxels(), sim->physics(), sim->destruction(), &sim->volumeSmoke(), scripts.get());
        tower = ElevatorSystem::findLabTower(sim->data());
        if (!tower) { std::fprintf(stderr, "no tower\n"); return false; }
        ElevatorSystem::claimLabTower(*tower, *doors);
        focus = Vec3(0.5f * (tower->aabbMin[0] + tower->aabbMax[0]) * VS, 6.0f, 0.5f * (tower->aabbMin[2] + tower->aabbMax[2]) * VS);
        feet = focus + Vec3(0, -2.0f, 30.0f);   // the "player" stands outside, away from every door
        for (int i = 0; i < 240 && !sim->voxels().regionLoadedAtVoxel((int)(focus.x / VS), (int)(focus.z / VS)); ++i) step(1.0f / 60.0f);
        step(1.0f);   // let the door scan run
        if (withLift) {
            lift = std::make_unique<ElevatorSystem>(sim->voxels(), sim->physics(), sim->destruction(), *doors, scripts.get());
            if (!lift->installLabTower(*tower)) { lift.reset(); return false; }
        }
        return true;
    }
    std::function<void(float)> playerStep;   // the player's fixed update, when a test has a player
    bool hooked = false;
    void stepOnce(float dt) {
        // as in the game: the doors, the elevator and the player are stepped with the physics (Simulation::onFixedStep, just
        // before each physics step, with that step's dt) - a rendered frame may hold no physics step or several
        if (!hooked) {
            sim->onFixedStep = [this](float h) {
                if (playerStep) playerStep(h);
                doors->update(h, focus, feet, 0.3f, 1.8f);
                if (lift) {
                    lift->update(h, feet);
                    lift->sounds.clear();
                }
            };
            hooked = true;
        }
        sim->update(dt, focus);
        sim->destruction().fx().clear();
        if (sim->volumeSmoke().enabled()) sim->volumeSmoke().update(dt);
        t += dt;
        if (csv && lift) {
            const auto& r = lift->ropes();
            float tmax = 0, tsum = 0;
            for (const auto& x : r) { tmax = std::max(tmax, std::max(x.tCar, x.tCw)); tsum += x.tCar; }
            std::fprintf(csv, "%.4f,%.4f,%.4f,%.4f,%.3f,%.1f,%.1f,%d,%.1f,%.1f,%d,%d,%d,%.1f\n", t, lift->carY(), lift->carSpeed(), lift->cwY(), lift->sheaveSpeed(),
                         lift->motorTorque(), lift->brakeTorque(), (int)lift->state(), tsum, tmax, lift->intactRopes(), lift->safetyEngaged() ? 1 : 0, lift->slipping() ? 1 : 0,
                         lift->carBufferForce());
        }
    }
    void step(float seconds, float dt = 1.0f / 60.0f) {
        const int n = std::max(1, (int)std::lround(seconds / dt));
        for (int i = 0; i < n; ++i) stepOnce(dt);
    }
    // runs until pred() or the time limit; returns the time it took (-1: limit reached)
    float until(const std::function<bool()>& pred, float limit, float dt = 1.0f / 60.0f) {
        const float t0 = t;
        while (t - t0 < limit) {
            stepOnce(dt);
            if (pred()) return t - t0;
        }
        return -1.0f;
    }
    void csvOpen(const char* id) {
        if (gCsvDir.empty()) return;
        csv = std::fopen((gCsvDir + "/" + id + ".csv").c_str(), "w");
        if (csv) std::fprintf(csv, "t,car_y,car_v,cw_y,sheave_w,motor_T,brake_T,state,sum_T_car,max_T,ropes,safety,slip,buffer_F\n");
    }
    void csvClose() { if (csv) std::fclose(csv); csv = nullptr; }
    ~Rig() {
        csvClose();
        lift.reset();
        doors.reset();
        scripts.reset();
        sim.reset();
    }
};

uint64_t doorVoxels(const DoorSystem& ds) {
    uint64_t n = 0;
    for (const auto& kv : ds.doors()) n += kv.second.voxels.size();
    return n;
}

// a closed, unlocked hinged door near the focus with open air on both sides (for the door tests)
const Door* pickDoor(Rig& R, bool locked, uint32_t notId = 0) {
    const Door* best = nullptr;
    float bd = 1e9f;
    for (const auto& kv : R.doors->doors()) {
        const Door& d = kv.second;
        if (d.kind != Door::Hinged || d.broken || d.controlled || d.locked != locked || d.id == notId || d.body.IsInvalid()) continue;
        const float dist = length(d.hinge - R.focus);
        if (dist < bd) { bd = dist; best = &d; }
    }
    return best;
}

std::string states(const std::vector<ElevatorSystem::State>& v) {
    std::string s;
    for (auto x : v) { if (!s.empty()) s += " > "; s += ElevatorSystem::stateName(x); }
    return s;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: mechtest <world_dir> [scripts_dir] [filter] [csv_dir]\n"); return 2; }
    const std::string worldDir = argv[1];
    const std::string scriptDir = argc > 2 ? argv[2] : "scripts";
    gFilter = argc > 3 ? argv[3] : "";
    if (gFilter == "all") gFilter.clear();
    gCsvDir = argc > 4 ? argv[4] : "";
    std::printf("=== mechtest: doors and elevator on %s (scripts: %s) ===\n", worldDir.c_str(), scriptDir.c_str());

    // developer aid: mechtest <world> <scripts> dump <x> <y> <z> - plan slices (z rows, x columns) round a world voxel
    if (gFilter == "dump" && argc > 6) {
        Rig R;
        if (!R.open(worldDir, scriptDir, false)) return 1;
        const int X = std::atoi(argv[4]), Y = std::atoi(argv[5]), Z = std::atoi(argv[6]);
        for (int yy = Y - 1; yy <= Y + 1; ++yy) {
            std::printf("y %d (x %d..%d across, z %d..%d down)\n", yy, X - 30, X + 30, Z - 6, Z + 6);
            for (int z = Z - 6; z <= Z + 6; ++z) {
                for (int x = X - 30; x <= X + 30; ++x) { const int v = R.sim->voxels().get(x, yy, z); std::printf("%c", v ? (v < 10 ? '0' + v : 'a' + (v - 10) % 26) : '.'); }
                std::printf("\n");
            }
        }
        { const uint8_t v = R.sim->voxels().get(X, Y, Z); std::printf("voxel %d %d %d: palette %d material %d\n", X, Y, Z, v, R.sim->destruction().materials().material[v]); }
        std::printf("tower aabb %d %d %d .. %d %d %d\n", R.tower->aabbMin[0], R.tower->aabbMin[1], R.tower->aabbMin[2], R.tower->aabbMax[0], R.tower->aabbMax[1], R.tower->aabbMax[2]);
        return 0;
    }
    // ------------------------------------------------------------------------------------------------ scripting host
    if (want("L1") || want("L2")) {
        ScriptHost sh;
        sh.init(scriptDir);
        const bool ok = sh.ok();
        const std::string p = sh.callStr("Prompt", "text", {{"what", ScriptHost::Val::str("door")}, {"state", ScriptHost::Val::str("closed")}});
        // cost of a call from the game loop (the elevator asks Button.lamp for each of its 20 buttons every frame it is drawn)
        const auto c0 = std::chrono::steady_clock::now();
        int lit = 0;
        for (int i = 0; i < 20000; ++i) {
            std::vector<ScriptHost::Val> r;
            if (sh.call("Button", "lamp", {{"floor", ScriptHost::Val::num(i % 20)}, {"registered", ScriptHost::Val::boolean(i % 3 == 0)}}, r) && !r.empty() && r[0].b) ++lit;
        }
        const double usPerCall = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - c0).count() / 20000.0;
        record("L1", "Lua 5.1 host loads the five scripts and answers", ok && sh.stats().scripts == 5 && !p.empty() && lit > 0,
               fmt("loaded %d scripts, Prompt.text(door, closed) = \"%s\", memory %zu KB; a call from C++ (table in, value out) costs %.2f us on this machine (20 000 calls)",
                   sh.stats().scripts, p.c_str(), sh.stats().memBytes / 1024, usPerCall));
        // sandbox: no io/os, no loading files, an endless loop is stopped by the instruction budget, the memory cap holds
        ScriptHost sb;
        sb.init(scriptDir);
        const bool noIo = sb.runChunk("return io ~= nil or os ~= nil or dofile ~= nil or loadfile ~= nil or require ~= nil", "sandbox") == 0;
        auto t0 = std::chrono::steady_clock::now();
        const bool loopStopped = sb.runChunk("while true do end", "loop") == -1;
        const double loopMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const bool memStopped = sb.runChunk("local s = string.rep('x', 16 * 1024 * 1024) return #s", "mem") == -1 && sb.stats().lastError.find("memory") != std::string::npos;
        const bool alive = !sb.callStr("Prompt", "text", {{"what", ScriptHost::Val::str("door")}, {"state", ScriptHost::Val::str("open")}}).empty();
        // escapes the first review found: catching the budget error with pcall and carrying on; coroutines; loading code at
        // run time (the way bytecode gets in); string.dump; precompiled chunks; a global table kept at the memory cap, after
        // which the host's own allocations used to fail outside protected mode (a Lua panic ends the process)
        auto t1 = std::chrono::steady_clock::now();
        const bool pcallLoop = sb.runChunk("local n = 0 while true do pcall(function() while true do end end) n = n + 1 end", "pcall-loop") == -1;
        const double pcallMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        const bool noLoaders = sb.runChunk("return load == nil and loadstring == nil and string.dump == nil and coroutine == nil and getfenv == nil", "loaders") == 1;
        const bool noBytecode = sb.runChunk(std::string("\x1bLua\x51\x00\x01\x04\x08\x04\x08\x00", 12), "bytecode") == -1;
        sb.runChunk("hog = {} for i = 1, 1e7 do hog[i] = string.rep('y', 100) .. i end", "hog");   // fills to the cap and keeps it
        std::vector<ScriptHost::Val> r;
        bool survived = true;
        for (int i = 0; i < 50; ++i) sb.call("Button", "lamp", {{"floor", ScriptHost::Val::num(i % 20)}, {"registered", ScriptHost::Val::boolean(true)}, {"pad", ScriptHost::Val::str(std::string(200, 'x'))}}, r);
        const bool answersAfterHog = !sb.callStr("Prompt", "text", {{"what", ScriptHost::Val::str("door")}, {"state", ScriptHost::Val::str("closed")}}).empty();
        record("L2", "Lua sandbox: no files, no code loading, budget and memory cap hold", noIo && loopStopped && memStopped && alive && pcallLoop && noLoaders && noBytecode && survived && answersAfterHog,
               fmt("io/os/dofile/require absent %d, endless loop stopped %d (%.1f ms), pcall-wrapped endless loops stopped %d (%.1f ms), load/loadstring/string.dump/coroutine/getfenv "
                   "absent %d, bytecode refused %d, 16 MB allocation refused %d (cap %zu MB); a global table kept at the cap: the host survived 50 calls and still answers %d "
                   "(state restarts %d); host answers after the tests %d",
                   noIo, loopStopped, loopMs, pcallLoop, pcallMs, noLoaders, noBytecode, memStopped, ScriptHost::kMemCap >> 20, answersAfterHog, sb.stats().restarts, alive));
    }

    // ------------------------------------------------------------------------------------------------ smoke event profiles
    if (want("SP")) {
        // the same 2 m^3 of broken material, three materials, each in its own open spot: what reaches the volumetric smoke and
        // the texture the renderer gets (gas / coarse / fine / soot, and the dust tint), after 3 s of the solver
        struct R0 { const char* name; int cls; double mass = 0; float coarse = 0, fine = 0, gas = 0, tint = 0; };
        R0 rows[] = {{"concrete", 0}, {"brick", 1}, {"glass", 2}, {"plaster", 5}};
        for (R0& row : rows) {
            Rig R;
            if (!R.open(worldDir, scriptDir, false)) break;
            R.sim->volumeSmoke().clear();
            Particles P;
            P.setVolumeSmoke(&R.sim->volumeSmoke());
            P.setEffects(2, 2, 2, 2, 2);
            const Vec3 at(R.focus.x + 60.0f, R.sim->terrain().height(R.focus.x + 60.0f, R.focus.z + 60.0f) + 3.0f, R.focus.z + 60.0f);
            P.materialDust(at, row.cls, 2.0f, false, 0xFF808080u);
            R.step(3.0f);
            VolumeSmoke& vs = R.sim->volumeSmoke();
            row.mass = vs.massIn(at - Vec3(30, 20, 30), at + Vec3(30, 30, 30));
            std::vector<uint8_t> rgba, ht;
            double wc = 0, wf = 0, wg = 0, wt = 0;
            for (int i = 0; i < vs.domainCount(); ++i) {
                vs.packVolume(i, rgba, ht);
                for (size_t c = 0; c * 4 < rgba.size(); ++c) {
                    wg += rgba[c * 4]; wc += rgba[c * 4 + 1]; wf += rgba[c * 4 + 2];
                    wt += (double)rgba[c * 4 + 1] * ht[c * 2 + 1] / 255.0;
                }
            }
            const double tot = std::max(1.0, wg + wc + wf);
            row.gas = (float)(wg / tot); row.coarse = (float)(wc / tot); row.fine = (float)(wf / tot);
            row.tint = wc > 0 ? (float)(wt / wc) : 0.0f;
        }
        std::string d;
        for (const R0& r : rows) d += fmt("%s: %.2f units, coarse %.0f %% fine %.0f %% gas %.0f %%, dust tint %.2f; ", r.name, r.mass, r.coarse * 100, r.fine * 100, r.gas * 100, r.tint);
        const R0 &co = rows[0], &br = rows[1], &gl = rows[2], &pl = rows[3];
        record("SP1", "material dust profiles: concrete, brick, glass, plaster differ in the volume", co.coarse > 0.9f && co.tint < 0.05f && br.coarse > 0.9f && br.tint > 0.9f &&
                                                                                                     gl.fine > 0.9f && pl.fine > 0.9f && co.mass > br.mass && br.mass > gl.mass,
               d + "(concrete pulverises most, brick dust is red-brown, glass and plaster are fine powder that hangs)");
        // every event profile with an amount of its own, through Particles::dustEvent, into an empty volume: the mass arrives in
        // the channel of the profile's kind (gas / coarse / fine) and the brick profile carries its tint
        std::string names;
        bool all = (int)Particles::DustEvent::Count == 9;
        {
            Rig R;
            if (R.open(worldDir, scriptDir, false)) {
                for (int e = 0; e < (int)Particles::DustEvent::Count; ++e) {
                    const auto& pr = Particles::dustProfile((Particles::DustEvent)e);
                    names += std::string(e ? "; " : "") + pr.name;
                    if (pr.perUnit <= 0.0f) { names += " (continuous emitter / blast: not an event amount)"; continue; }
                    R.sim->volumeSmoke().clear();
                    Particles P;
                    P.setVolumeSmoke(&R.sim->volumeSmoke());
                    P.setEffects(2, 2, 2, 2, 2);
                    // in open air (25 m up: an emission into solid cells has nowhere to go)
                    const Vec3 at(R.focus.x + 60.0f, R.sim->terrain().height(R.focus.x + 60.0f, R.focus.z + 60.0f) + 25.0f, R.focus.z + 60.0f);
                    P.dustEvent((Particles::DustEvent)e, at, 1.0f, 0xFF808080u);
                    const Vec3 a = at - Vec3(20, 10, 20), b = at + Vec3(20, 20, 20);
                    double ch[3] = {0, 0, 0};
                    for (int k = 0; k < 3; ++k)
                        for (float x = a.x; x < b.x; x += 0.5f) for (float y = a.y; y < b.y; y += 0.5f) for (float z = a.z; z < b.z; z += 0.5f) ch[k] += R.sim->volumeSmoke().channelAt(Vec3(x, y, z), k);
                    const int want = pr.kind == (int)SmokeKind::GlassDust ? 2 : (pr.kind == (int)SmokeKind::ConcreteDust || pr.kind == (int)SmokeKind::BrickDust) ? 1 : 0;
                    const double tot = ch[0] + ch[1] + ch[2];
                    const bool good = tot > 0 && ch[want] / tot > 0.99;
                    all = all && good;
                    names += fmt(" -> %.2f units, %.0f %% in its channel", R.sim->volumeSmoke().massIn(a, b), tot > 0 ? 100.0 * ch[want] / tot : 0.0);
                }
            } else all = false;
        }
        record("SP2", "every event profile reaches the volume in its own channel", all, names);
    }

    // ------------------------------------------------------------------------------------------------ doors
    if (want("DR")) {
        Rig R;
        if (!R.open(worldDir, scriptDir, false)) { record("DR0", "open the laboratory", false, "failed"); return 1; }
        const auto& st = R.doors->stats();
        int hinged = 0, roll = 0, locked = 0, bodies = 0;
        for (const auto& kv : R.doors->doors()) {
            hinged += kv.second.kind == Door::Hinged;
            roll += kv.second.kind == Door::RollUp;
            locked += kv.second.locked;
            bodies += !kv.second.body.IsInvalid();
        }
        const uint64_t dv = doorVoxels(*R.doors);
        const auto& L = R.sim->destruction().ledger();
        // independent of the bookkeeping: every leaf voxel a door holds is gone from the world (and every door sits in a frame)
        uint64_t stillSolid = 0;
        int framed = 0;
        for (const auto& kv : R.doors->doors()) {
            for (const DoorVoxel& v : kv.second.voxels) stillSolid += R.sim->voxels().get(v.x, v.y, v.z) != 0;
            framed += !kv.second.broken;
        }
        record("DR1", "door leaves found, made doors, voxels booked as fittings", hinged > 10 && dv == L.toFittings && stillSolid == 0 && framed == st.found,
               fmt("%d doors (%d hinged, %d roll-up, %d locked), %d with bodies near the focus, %d chunks scanned (last scan %.1f ms); leaf voxels %llu, ledger toFittings %llu, "
                   "leaf voxels still solid in the world %llu",
                   st.found, hinged, roll, locked, bodies, st.chunksScanned, st.lastScanMs, (unsigned long long)dv, (unsigned long long)L.toFittings, (unsigned long long)stillSolid));

        const Door* d0 = pickDoor(R, false);
        if (!d0) { record("DR2", "a door near the tower", false, "none"); }
        else {
            const uint32_t id = d0->id;
            const Door& d = *R.doors->door(id);
            if (std::getenv("MECH_DUMP")) {   // developer aid: a plan slice round the door at 0.2 m above its sill
                std::printf("door %u box x %d..%d y %d..%d z %d..%d hinge %.2f %.2f %.2f along %.1f %.1f normal %.1f %.1f swing %d\n", d.id, d.vx0, d.vx1, d.vy0, d.vy1, d.vz0, d.vz1,
                            d.hinge.x, d.hinge.y, d.hinge.z, d.along.x, d.along.z, d.normal.x, d.normal.z, d.swing);
                for (int yy : {d.vy0 - 1, d.vy0, d.vy0 + 1, d.vy0 + 2}) {
                    std::printf("y %d\n", yy);
                    for (int z = d.vz0 - 12; z <= d.vz1 + 12; ++z) {
                        for (int x = d.vx0 - 12; x <= d.vx1 + 12; ++x) { const int v = R.sim->voxels().get(x, yy, z); std::printf("%c", v ? (v < 10 ? '0' + v : 'a' + (v - 10) % 26) : '.'); }
                        std::printf("\n");
                    }
                }
            }
            // stand in front of it, on its normal side, a metre away, at eye height; looking at the leaf
            const Vec3 mid = d.hinge + d.along * (0.5f * d.width) + Vec3(0, 1.0f, 0);
            const Vec3 eye = mid + d.normal * 1.2f + Vec3(0, 0.6f, 0);
            const Vec3 fwd = normalize(mid - eye);
            R.feet = eye - Vec3(0, 1.6f, 0);
            DoorSystem::Target tg;
            const bool seen = R.doors->target(eye, fwd, tg);
            const std::string p0 = tg.prompt;
            // ray through the doorway (at 1 m) along the normal: hits the leaf when closed
            auto rayHitsDoor = [&]() {
                const Vec3 o = mid + d.normal * 0.8f;
                Physics::RayHit h = R.sim->physics().castRayNoChunks(o, d.normal * -1.0f, 1.6f);
                return h.hit && h.body == d.body;
            };
            const bool blockedClosed = rayHitsDoor();
            std::string msg;
            const std::string snd = R.doors->interact(id, R.feet, msg);
            const Vec3 feetAtDoor = R.feet;
            R.feet = mid + d.normal * 2.4f - Vec3(0, 1.0f, 0);   // the player steps back out of the leaf's way
            const float tOpen = R.until([&] { return d.pos >= d.maxPos - 1e-3f; }, 4.0f);
            R.step(0.1f);   // the kinematic body reaches the leaf's pose one physics step later
            tg = DoorSystem::Target();
            R.doors->target(eye, fwd, tg);
            const std::string p1 = tg.prompt;
            const bool passOpen = !rayHitsDoor();
            // the body really turned: its rotation about +Y equals the leaf angle
            Vec3 c; Quat q, q0;
            d.pose(c, q);
            d.poseAt(0.0f, c, q0);
            const JPH::Quat bq = R.sim->physics().bi().GetRotation(d.body);
            const JPH::Quat rel = bq * toJ(q0).Conjugated();   // the body's turn from the closed pose
            const float angErr = std::fabs(2.0f * std::acos(std::min(1.0f, std::fabs(rel.GetW()))) - d.pos);
            record("DR2", "[E] opens a hinged door: the leaf and its collision turn", seen && p0.find("Open") != std::string::npos && p1.find("Close") != std::string::npos && tOpen > 0 &&
                                                                                       passOpen && blockedClosed && angErr < 0.02f,
                   fmt("door %u (%.2f x %.2f m) prompt \"%s\" -> E (sound %s, \"%s\") -> open in %.2f s to %.0f deg, prompt now \"%s\"; ray through the doorway: closed hit the leaf %d, open passes %d; body angle error %.3f rad",
                       id, d.width, d.height, p0.c_str(), snd.c_str(), msg.c_str(), tOpen, d.pos * 57.3f, p1.c_str(), blockedClosed, passOpen, angErr));
            R.doors->interact(id, feetAtDoor, msg);
            const float tClose = R.until([&] { return d.closed(); }, 4.0f);
            record("DR3", "[E] closes it again; the doorway is blocked again", tClose > 0 && rayHitsDoor(), fmt("closed in %.2f s, ray blocked %d", tClose, rayHitsDoor()));

            // obstruction 1: a 60 kg crate in the swing path - the opening leaf stops against it (it does not shove it away)
            R.doors->interact(id, feetAtDoor, msg);
            R.step(0.1f);
            const Door& dd = *R.doors->door(id);
            Vec3 cc; Quat qq;
            dd.poseAt(dd.maxPos * 0.8f, cc, qq);
            const Vec3 crateAt = cc + Vec3(0, -0.55f * dd.height + 0.2f, 0);
            JPH::BodyCreationSettings bs(new JPH::BoxShape(JPH::Vec3(0.2f, 0.2f, 0.2f)), toJR(crateAt), JPH::Quat::sIdentity(), JPH::EMotionType::Dynamic, Layers::MOVING);
            bs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
            bs.mMassPropertiesOverride.mMass = 60.0f;
            const JPH::BodyID crate = R.sim->physics().bi().CreateAndAddBody(bs, JPH::EActivation::Activate);
            const int blocked0 = R.doors->stats().blockedEvents;
            R.step(3.0f);
            const int blocked1 = R.doors->stats().blockedEvents;
            const float stopAt = dd.pos;
            const float crateMoved = length(fromJ(R.sim->physics().bi().GetPosition(crate)) - crateAt);
            record("DR4", "obstruction: an opening leaf stops against a crate in its way", blocked1 > blocked0 && stopAt < dd.maxPos - 0.05f && crateMoved < 0.3f,
                   fmt("stopped at %.0f of %.0f deg (target now %.0f), blocked events %d -> %d, crate moved %.2f m (it settled on the floor)", stopAt * 57.3f, dd.maxPos * 57.3f,
                       dd.target * 57.3f, blocked0, blocked1, crateMoved));
            R.sim->physics().bi().RemoveBody(crate);
            R.sim->physics().bi().DestroyBody(crate);
            // obstruction 2: closing onto the player standing in the doorway - it stops, and after 0.6 s Door.on_blocked re-opens it
            R.doors->doorMut(id)->target = dd.maxPos;   // (set-up: fully open)
            R.until([&] { return dd.pos >= dd.maxPos - 1e-3f; }, 4.0f);
            R.feet = mid - Vec3(0, 1.0f, 0) - dd.normal * 0.1f;   // standing in the doorway
            R.doors->interact(id, R.feet, msg);                  // [E]: close
            float minPos = dd.pos;
            bool reopened = false;
            const int b2 = R.doors->stats().blockedEvents;
            R.until([&] { minPos = std::min(minPos, dd.pos); reopened = reopened || (dd.target >= dd.maxPos - 1e-3f && minPos < dd.maxPos - 0.05f); return reopened && dd.pos >= dd.maxPos - 1e-3f; }, 6.0f);
            R.feet = feetAtDoor + dd.normal * 1.2f;   // the player walks on, then [E]: close
            std::string msg2;
            R.doors->interact(id, R.feet, msg2);
            const float tc = R.until([&] { return dd.closed(); }, 4.0f);
            record("DR4b", "closing onto the player: the leaf stops, re-opens (script), closes when clear", reopened && R.doors->stats().blockedEvents > b2 && tc > 0 && minPos > 0.2f,
                   fmt("closed down to %.0f deg against the player, re-opened %d (Door.on_blocked after 0.6 s), closed %.2f s after the player left", minPos * 57.3f, reopened, tc));

            // smoke: a closed door is a smoke blocker; an open one is not
            bool blockerClosed = false, blockerOpen = false;
            auto hasBlocker = [&](const Door& x) {
                for (const auto& b : R.sim->volumeSmoke().blockers())
                    if (b.x0 <= x.vx0 && b.x1 >= x.vx1 && b.y0 <= x.vy0 && b.y1 >= x.vy1 && b.z0 <= x.vz0 && b.z1 >= x.vz1) return true;
                return false;
            };
            R.doors->doorMut(id)->target = 0.0f;
            R.until([&] { return dd.closed(); }, 4.0f);
            R.step(0.2f);
            blockerClosed = hasBlocker(dd);
            R.doors->doorMut(id)->target = dd.maxPos;
            R.until([&] { return dd.pos >= dd.maxPos - 1e-3f; }, 4.0f);
            R.step(0.2f);
            blockerOpen = hasBlocker(dd);
            record("DR5", "a closed door blocks the volumetric smoke, an open one lets it through", blockerClosed && !blockerOpen,
                   fmt("blocker while closed %d, while open %d (%zu blockers in all)", blockerClosed, blockerOpen, R.sim->volumeSmoke().blockers().size()));
            R.doors->doorMut(id)->target = 0.0f;
            R.until([&] { return dd.closed(); }, 4.0f);
        }
        // locked doors rattle
        if (const Door* lk = pickDoor(R, true)) {
            std::string msg;
            const std::string snd = R.doors->interact(lk->id, R.feet, msg);
            R.step(0.5f);
            record("DR6", "a locked door does not open (rattle)", R.doors->door(lk->id)->closed() && snd == "door_locked", fmt("door %u: sound %s, \"%s\"", lk->id, snd.c_str(), msg.c_str()));
        } else record("DR6", "a locked door does not open (rattle)", false, "no locked door with a body near the focus");
        // roll-up: the service door in the tower's north face (the player walks there: doors are found round the player)
        {
            const Vec3 keepFocus = R.focus;
            R.focus = Vec3(R.focus.x, 4.5f, R.tower->aabbMin[2] * VS + 2.0f);
            R.step(1.0f);
            const Door* ru = nullptr;
            for (const auto& kv : R.doors->doors()) if (kv.second.kind == Door::RollUp && !kv.second.body.IsInvalid()) { ru = &kv.second; break; }
            if (ru) {
                Door* m = R.doors->doorMut(ru->id);
                m->locked = false;   // the roll-ups are locked by default: a technician's key
                std::string msg;
                R.doors->interact(ru->id, R.feet, msg);
                const float tUp = R.until([&] { return m->pos >= m->maxPos - 1e-3f; }, 8.0f);
                const JPH::RVec3 bp = R.sim->physics().bi().GetPosition(m->body);
                record("DR7", "a roll-up door rises with its collision", tUp > 0 && (float)bp.GetY() > m->hinge.y + 0.5f * m->height + 0.8f * m->maxPos,
                       fmt("door %u (%.2f x %.2f m): raised %.2f m in %.2f s, body centre at %.2f m (closed %.2f)", m->id, m->width, m->height, m->pos, tUp, (float)bp.GetY(), m->hinge.y + 0.5f * m->height));
            } else record("DR7", "a roll-up door rises with its collision", false, "no roll-up door near the focus");
            R.focus = keepFocus;
        }
        // blast: the leaf is blown off as a voxel body, its voxels booked back
        if (const Door* bd = pickDoor(R, false)) {
            const uint64_t f2b0 = R.sim->destruction().ledger().fittingsToBodies;
            const size_t nv = bd->voxels.size();
            const uint32_t id = bd->id;
            const int bodies0 = (int)R.sim->destruction().bodies().size();
            std::map<uint32_t, size_t> intact;
            for (const auto& kv : R.doors->doors()) if (!kv.second.broken) intact[kv.first] = kv.second.voxels.size();
            const Vec3 blast = bd->hinge + bd->along * (0.5f * bd->width) + bd->normal * 1.0f + Vec3(0, 1.0f, 0);
            if (std::getenv("MECH_DUMP")) {
                Vec3 c; Quat q;
                bd->pose(c, q);
                std::printf("DR8: door %u hp %.2f pos %.2f centre %.2f %.2f %.2f blast %.2f %.2f %.2f dist %.2f\n", bd->id, bd->hp, bd->pos, c.x, c.y, c.z, blast.x, blast.y, blast.z, length(c - blast));
            }
            R.doors->onExplosion(blast, 3.0f, 3.0f);   // a 3 m blast 1 m from the leaf (a steel door takes about twice the blast of a wooden one)
            R.step(0.5f);
            const Door* after = R.doors->door(id);
            const uint64_t f2b = R.sim->destruction().ledger().fittingsToBodies - f2b0;
            uint64_t blownVox = 0;
            int blown = 0;
            for (const auto& kv : intact) if (R.doors->door(kv.first)->broken) { blownVox += kv.second; ++blown; }
            record("DR8", "a blast blows doors off: they become debris, their voxels are booked", after && after->broken && f2b == blownVox && (int)R.sim->destruction().bodies().size() >= bodies0 + blown,
                   fmt("door %u (%zu leaf voxels) broken %d; %d doors blown off in all holding %llu voxels -> fittingsToBodies +%llu; voxel bodies %d -> %zu", id, nv, after ? after->broken : 0,
                       blown, (unsigned long long)blownVox, (unsigned long long)f2b, bodies0, R.sim->destruction().bodies().size()));
        }
        // the wall round a door is destroyed: the door does not hang in the air, it falls as debris
        if (const Door* fd = pickDoor(R, false)) {
            const uint32_t id = fd->id;
            Vec3 c; Quat q;
            fd->pose(c, q);
            const int fell0 = R.doors->stats().fellWithWall;
            // cut the jambs, the lintel and the sill (a hole round the door, as a blast or a collapse would leave)
            const uint64_t carved = (uint64_t)R.sim->destruction().carve(c, 0.5f * fd->width + 0.9f, 60.0f, false);
            R.step(1.5f);
            const Door* after = R.doors->door(id);
            record("DR10", "a door whose wall is destroyed falls as debris", after && after->broken && R.doors->stats().fellWithWall > fell0,
                   fmt("door %u: %llu wall voxels carved round it, broken %d, doors fallen with their wall %d", id, (unsigned long long)carved, after ? after->broken : 0,
                       R.doors->stats().fellWithWall));
        }
        // prompt fades: nothing in reach far away
        {
            DoorSystem::Target tg;
            const bool none = !R.doors->target(R.focus + Vec3(0, 40.0f, 400.0f), Vec3(0, 0, 1), tg);
            record("DR9", "no prompt when nothing is in reach", none, none ? "none" : tg.prompt);
        }
    }

    // ------------------------------------------------------------------------------------------------ pictures (headless preview)
    // mechtest <world> <scripts> VIS <out_dir>: software-preview frames of the real simulation state - voxels, bodies, smoke and
    // the cube instances that ElevatorSystem::draw / DoorSystem::draw produce for the game. NOT the game's renderer.
    if (gFilter == "VIS") {
        const std::string out = gCsvDir.empty() ? std::string(".") : gCsvDir;
        auto shot = [&](Rig& R, const char* name, const Vec3& eye, const Vec3& at, float clipZ, float fov = 55.0f) {
            FrameData F;
            if (R.lift) R.lift->draw(F, eye);
            R.doors->draw(F, eye);
            preview::Scene sc;
            sc.world = &R.sim->voxels(); sc.des = &R.sim->destruction(); sc.mt = &R.sim->destruction().materials(); sc.terrain = &R.sim->terrain();
            sc.smoke = &R.sim->volumeSmoke(); sc.cubes = &F.cubes; sc.clipMaxZ = clipZ;
            preview::Cam cam;
            cam.eye = eye; cam.target = at; cam.fovDeg = fov; cam.w = 800; cam.h = 450;
            std::vector<uint8_t> rgb;
            preview::render(sc, cam, rgb);
            preview::writePpm(out + "/" + name + ".ppm", rgb, cam.w, cam.h);
            std::printf("frame %s: %zu cube instances\n", name, F.cubes.size());
        };
        {
            Rig R;
            if (!R.open(worldDir, scriptDir, true)) return 1;
            auto& E = *R.lift;
            const Vec3 c = E.carCentreForTest();
            E.callAt(0);
            R.until([&] { return E.state() == ElevatorSystem::State::Boarding; }, 10.0f);
            R.step(0.5f);
            // a section through lift shaft A at the ground floor: the near half of the tower cut away
            shot(R, "elevator_1_shaft_ground_floor", Vec3(c.x + 3.0f, E.landingY(0) + 2.2f, c.z + 7.5f), Vec3(c.x - 0.3f, E.landingY(0) + 1.3f, c.z), c.z + 0.9f);
            // from the lobby, looking at the open landing doors and into the car
            shot(R, "elevator_2_landing_doors_open", Vec3(E.doorXForTest() - 4.0f, E.landingY(0) + 1.6f, c.z + 0.6f), Vec3(E.doorXForTest(), E.landingY(0) + 1.2f, c.z), 1e30f, 60.0f);
            // inside the car, looking at the front wall: the operating panel and the indicator
            shot(R, "elevator_3_car_interior_panel", Vec3(c.x + 0.55f, E.landingY(0) + 1.6f, c.z - 0.35f), Vec3(c.x - 0.7f, E.landingY(0) + 1.3f, c.z + 0.45f), 1e30f, 70.0f);
            // travelling: send it to floor 12 and catch it at full speed, with the counterweight passing
            E.selectFloor(12);
            R.until([&] { return E.state() == ElevatorSystem::State::Moving && std::fabs(E.carSpeed()) > 1.9f && std::fabs(E.carY() - E.cwY()) < 6.0f; }, 40.0f);
            const Vec3 c2 = E.carCentreForTest();
            shot(R, "elevator_4_shaft_car_meets_counterweight", Vec3(c2.x + 3.5f, c2.y + 1.0f, c2.z + 8.5f), Vec3(c2.x + 0.8f, c2.y, c2.z), c2.z + 0.9f);
            R.until([&] { return E.state() == ElevatorSystem::State::Boarding; }, 40.0f);
            // the machine room: traction sheave, motor, brake, deflector, ropes going down
            const Vec3 m = E.machinePosForTest();
            shot(R, "elevator_5_machine_room", Vec3(m.x + 2.8f, m.y + 2.4f, m.z + 4.0f), Vec3(m.x - 0.4f, m.y + 0.6f, m.z), m.z + 1.4f);
        }
        {
            Rig R;
            if (!R.open(worldDir, scriptDir, true)) return 1;
            auto& E = *R.lift;
            E.teleportCar(12);
            R.step(1.0f);
            E.runTest("ropes_one_by_one");
            R.until([&] { return E.intactRopes() <= 3; }, 30.0f);
            const Vec3 c = E.carCentreForTest();
            shot(R, "elevator_6_three_ropes_broken", Vec3(c.x + 3.0f, c.y + 2.0f, c.z + 7.5f), Vec3(c.x - 0.2f, c.y + 1.5f, c.z), c.z + 0.9f);
            R.until([&] { return E.safetyEngaged() && std::fabs(E.carSpeed()) < 0.01f; }, 30.0f);
            R.step(2.0f);
            const Vec3 c2 = E.carCentreForTest();
            shot(R, "elevator_7_all_ropes_broken_safety_gear_holds", Vec3(c2.x + 3.0f, c2.y + 2.0f, c2.z + 7.5f), Vec3(c2.x - 0.2f, c2.y + 1.2f, c2.z), c2.z + 0.9f);
        }
        {
            Rig R;
            if (!R.open(worldDir, scriptDir, false)) return 1;
            if (const Door* d = pickDoor(R, false)) {
                const Vec3 mid = d->hinge + d->along * (0.5f * d->width) + Vec3(0, 1.0f, 0);
                const Vec3 eye = mid + d->normal * 3.2f + d->along * 1.2f + Vec3(0, 0.7f, 0);
                shot(R, "door_1_closed", eye, mid, 1e30f, 60.0f);
                R.doors->doorMut(d->id)->target = d->maxPos;
                R.until([&] { return d->pos >= d->maxPos - 1e-3f; }, 4.0f);
                R.step(0.2f);
                shot(R, "door_2_open", eye, mid, 1e30f, 60.0f);
            }
        }
        return 0;
    }

    // ------------------------------------------------------------------------------------------------ elevator
    bool anyE = false;
    for (const char* e : {"E01", "E02", "E03", "E04", "E05", "E06", "E07", "E08", "E09", "E10", "E11", "E12", "E13", "E14", "E15", "E16", "E17", "E18", "E19", "E20", "E21", "E22"}) anyE = anyE || want(e);
    if (!anyE) { std::printf("=== mechtest: %d passed, %d failed -> %s ===\n", gPass, gFail, gFail ? "FAILED" : "PASSED"); return gFail ? 1 : 0; }

    // each test opens the laboratory fresh (the failure tests leave the elevator wrecked)
    auto fresh = [&](Rig& R, const char* id) {
        if (!R.open(worldDir, scriptDir, true)) { record(id, "open the laboratory and install the elevator", false, "installation failed"); return false; }
        R.csvOpen(id);
        return true;
    };
    const float g = 9.81f;
    if (want("E01")) {
        Rig R;
        if (fresh(R, "E01")) {
            auto& E = *R.lift;
            int doorsOk = 0;
            for (int f = 0; f < E.floors(); ++f) doorsOk += E.landingDoor(f) && R.doors->door(E.landingDoor(f)) && R.doors->door(E.landingDoor(f))->controlled;
            const auto& L = R.sim->destruction().ledger();
            // the books: every fitting voxel is a door leaf or a voxel the installation cut, and the pit is open
            int pitSolid = 0;
            const Vec3 pc = E.carCentreForTest();
            for (float dy = 0.1f; dy < 1.4f; dy += 0.25f) pitSolid += R.sim->voxels().get((int)std::floor(pc.x / VS), (int)std::floor((E.landingY(0) - dy) / VS), (int)std::floor(pc.z / VS)) != 0;
            record("E01", "installation: shaft, 20 landings with sliding landing doors, books", E.floors() == 20 && doorsOk == 20 && E.carvedForTest() > 0 &&
                                                                                                      L.toFittings == doorVoxels(*R.doors) + E.carvedForTest() && pitSolid == 0,
                   fmt("%d landings (%.2f .. %.2f m), %d landing doors driven by the elevator, %zu ropes, car %.0f kg, counterweight %.0f kg; fittings booked %llu = door leaves %llu "
                       "+ pit and rope holes %llu; pit below the lowest landing open (%d solid samples)",
                       E.floors(), E.landingY(0), E.landingY(E.floors() - 1), doorsOk, E.ropes().size(), E.carMass(), E.cwMass(), (unsigned long long)L.toFittings,
                       (unsigned long long)doorVoxels(*R.doors), (unsigned long long)E.carvedForTest(), pitSolid));
        }
    }
    if (want("E02")) {
        Rig R;
        if (fresh(R, "E02")) {
            auto& E = *R.lift;
            const float y0 = E.carY();
            R.step(5.0f);
            float tmin = 1e9f, tmax = 0, sum = 0;
            for (const auto& r : E.ropes()) { tmin = std::min(tmin, r.tCar); tmax = std::max(tmax, r.tCar); sum += r.tCar; }
            const float expect = E.carMass() * g;
            record("E02", "standing at the ground floor: the ropes share the car's weight, the brake holds", std::fabs(E.carY() - y0) < 0.01f && std::fabs(sum - expect) / expect < 0.03f &&
                                                                                                                       tmax / std::max(1.0f, tmin) < 1.6f && E.brakeApplied(),
                   fmt("car moved %.1f mm in 5 s; rope tensions %.2f .. %.2f kN (sum %.2f kN, car weight %.2f kN), brake torque %.0f N m, state %s", (E.carY() - y0) * 1000.0f, tmin / 1000.0f,
                       tmax / 1000.0f, sum / 1000.0f, expect / 1000.0f, E.brakeTorque(), ElevatorSystem::stateName(E.state())));
        }
    }
    if (want("E03") || want("E04")) {
        Rig R;
        if (fresh(R, "E03")) {
            auto& E = *R.lift;
            std::vector<ElevatorSystem::State> seq{E.state()};
            float vmax = 0, amax = 0, vPrev = 0;
            const float th0 = E.sheaveAngle();
            const float y0 = E.carY();
            E.selectFloor(10);
            const float tt = R.until([&] {
                if (seq.back() != E.state()) seq.push_back(E.state());
                vmax = std::max(vmax, std::fabs(E.carSpeed()));
                amax = std::max(amax, std::fabs(E.carSpeed() - vPrev) * 60.0f);
                vPrev = E.carSpeed();
                return E.state() == ElevatorSystem::State::Boarding;
            }, 60.0f);
            const float level = (E.carY() - E.landingY(10)) * 1000.0f;
            // the sheave turned by the rope travel (no slip): r * dtheta = car travel (within the rope stretch)
            const float travel = E.carY() - y0, sheave = (E.sheaveAngle() - th0) * 0.32f;
            record("E03", "a car call to floor 10: drives there, levels, opens", tt > 0 && std::fabs(level) < 10.0f && vmax <= 2.1f && amax < 1.5f && std::fabs(sheave - travel) < 0.05f,
                   fmt("arrived and opened after %.1f s; levelling error %.1f mm; peak speed %.2f m/s (rated 2.0), peak acceleration %.2f m/s^2; car travel %.3f m, sheave rim travel %.3f m",
                       tt, level, vmax, amax, travel, sheave));
            const bool order = seq.size() >= 7;
            record("E04", "the state machine runs its sequence", order && states(seq).find("Moving > Approaching Floor > Leveling > Stopped > Door Opening at Destination > Boarding") != std::string::npos,
                   states(seq));
            // close and return to Idle
            const float tIdle = R.until([&] { return E.state() == ElevatorSystem::State::Idle && E.doorsClosed(); }, 15.0f);
            record("E05", "after the dwell the doors close and the car goes idle", tIdle > 0, fmt("idle after %.1f s, doors closed %d", tIdle, E.doorsClosed()));
        }
    }
    if (want("E06")) {
        Rig R;
        if (fresh(R, "E06")) {
            auto& E = *R.lift;
            E.callAt(0);   // at the ground floor already: the doors open
            R.until([&] { return E.state() == ElevatorSystem::State::Boarding; }, 10.0f);
            R.until([&] { return E.state() == ElevatorSystem::State::DoorClosing; }, 10.0f);
            R.step(0.4f);
            E.setDoorBlock(true);   // something in the doorway (the developer's door-obstruction switch: the same input as the light curtain)
            R.step(0.2f);
            const bool reopened = E.state() == ElevatorSystem::State::DoorOpening || E.state() == ElevatorSystem::State::Boarding;
            R.step(6.0f);
            const bool heldOpen = E.carDoorOpen();
            E.setDoorBlock(false);
            const float tc = R.until([&] { return E.state() == ElevatorSystem::State::Idle && E.doorsClosed(); }, 15.0f);
            record("E06", "an obstructed door re-opens and holds; it closes when clear", reopened && heldOpen && tc > 0,
                   fmt("re-opened %d, held open while blocked %d, closed and idle %.1f s after clearing", reopened, heldOpen, tc));
        }
    }
    if (want("E07")) {
        Rig R;
        if (fresh(R, "E07")) {
            auto& E = *R.lift;
            E.selectFloor(5);
            E.callAt(12);
            E.callAt(3);
            std::vector<int> stops;
            R.until([&] {
                if (E.state() == ElevatorSystem::State::Stopped && (stops.empty() || stops.back() != E.currentFloor())) stops.push_back(E.currentFloor());
                return stops.size() >= 3;
            }, 120.0f);
            std::string s;
            for (int x : stops) s += std::to_string(x) + " ";
            record("E07", "collective control: calls 5, 12, 3 served going up, then down", stops == std::vector<int>({3, 5, 12}) || stops == std::vector<int>({5, 12, 3}),
                   "stops: " + s + "(scripts/elevator_controller.lua: collective, nearest call in the direction of travel)");
        }
    }
    if (want("E08")) {
        Rig R;
        if (fresh(R, "E08")) {
            auto& E = *R.lift;
            E.selectFloor(6);
            R.until([&] { return E.state() == ElevatorSystem::State::Moving && std::fabs(E.carSpeed()) > 1.5f; }, 20.0f);
            float before = 0;
            for (const auto& r : E.ropes()) before = std::max(before, r.tCar);
            E.breakRope(2);
            float peak = 0;
            const float tt = R.until([&] { for (const auto& r : E.ropes()) peak = std::max(peak, r.tCar); return E.state() == ElevatorSystem::State::Boarding; }, 40.0f);
            R.step(1.0f);
            float after = 0;
            for (const auto& r : E.ropes()) after = std::max(after, r.tCar);
            record("E08", "one rope breaks at full speed: the other five carry the car", E.intactRopes() == 5 && tt > 0 && after > before * 1.1f,
                   fmt("%d ropes left; highest rope tension %.2f kN before, %.2f kN peak after the break, %.2f kN standing (x %.2f); the car still reached floor 6 (%.1f s)", E.intactRopes(),
                       before / 1000.0f, peak / 1000.0f, after / 1000.0f, after / std::max(1.0f, before), tt));
        }
    }
    auto freeFall = [&](const char* id, const char* name, const char* test, bool expectArrest) {
        Rig R;
        if (!fresh(R, id)) return;
        auto& E = *R.lift;
        E.teleportCar(12);
        R.step(1.0f);
        E.runTest(test);
        float vmin = 0, yLost = -1, vLost = 0;
        float meanT[7] = {}, nT[7] = {};   // the mean rope tension (at the sheave) while n ropes remain: they share the load
        R.until([&] {
            vmin = std::min(vmin, E.carSpeed());
            const int n = E.intactRopes();
            if (n > 0) {
                float sum = 0;
                for (const auto& r : E.ropes()) if (!r.broken) sum += r.tSheave;
                meanT[n] += sum / n;
                nT[n] += 1;
            }
            if (E.intactRopes() == 0 && yLost < -0.5f) { yLost = E.carY(); vLost = E.carSpeed(); }
            return yLost > -0.5f && ((E.safetyEngaged() && std::fabs(E.carSpeed()) < 0.01f) || E.onBuffer() || E.impactSpeed() > 0.5f);
        }, 40.0f);
        R.step(2.0f);
        float maxPeak = 0;
        for (const auto& r : E.ropes()) maxPeak = std::max(maxPeak, r.peak);
        std::string shares;
        for (int n = 6; n >= 1; --n)
            if (nT[n] > 0) shares += fmt("%d ropes %.2f kN, ", n, meanT[n] / nT[n] / 1000.0f);
        const float drop = yLost - E.carY();
        const bool arrested = E.safetyEngaged() && E.carY() > E.landingY(0) + 1.0f;
        std::string log;
        for (size_t i = E.log.size() > 9 ? E.log.size() - 9 : 0; i < E.log.size(); ++i) log += E.log[i].substr(10) + "; ";
        if (expectArrest)
            record(id, name, arrested && E.governorTripped() && E.peakDecel() < 2.5f && yLost > 0,
                   fmt("last rope gone at %.2f m moving %.2f m/s; fell %.2f m, top speed down %.2f m/s, governor %d, safety gear %d, car held at %.2f m (ground floor %.2f); peak "
                       "deceleration %.2f g (50 ms average); mean tension per remaining rope: %shighest seen %.1f kN of %.1f kN breaking load. Log: %s", yLost, vLost, drop, -vmin,
                       E.governorTripped(), E.safetyEngaged(), E.carY(), E.landingY(0), E.peakDecel(), shares.c_str(), maxPeak / 1000.0f, E.ropes()[0].breakN / 1000.0f, log.c_str()));
        else
            record(id, name, !arrested && E.impactSpeed() > 8.0f,
                   fmt("last rope gone at %.2f m; fell %.2f m to the pit, impact %.1f m/s on the buffers (rated buffer speed about 2.3 m/s): the failure is unsurvivable as it would "
                       "be. Log: %s", yLost, drop, E.impactSpeed(), log.c_str()));
    };
    if (want("E09")) freeFall("E09", "ropes cut one by one at full speed: load shared, then governor + safety gear", "ropes_one_by_one", true);
    if (want("E10")) freeFall("E10", "free fall (all ropes at once) with the safety gear in service", "free_fall_safety", true);
    if (want("E11")) freeFall("E11", "free fall with the safety gear disabled (developer): the car hits the pit", "free_fall_unprotected", false);
    auto stopTest = [&](const char* id, const char* name, const char* test, bool power) {
        Rig R;
        if (!fresh(R, id)) return;
        auto& E = *R.lift;
        E.runTest(test);
        float v0 = 0, y0 = 0, t0 = -1;
        const float ts = R.until([&] {
            if (t0 < 0 && (power ? !E.power() : E.motorFailed())) { v0 = E.carSpeed(); y0 = E.carY(); t0 = R.t; }
            return t0 >= 0 && std::fabs(E.carSpeed()) < 0.01f && R.t > t0 + 0.05f;
        }, 20.0f);
        const float stopT = R.t - t0;
        R.step(3.0f);
        const float held = std::fabs(E.carSpeed());
        record(id, name, ts > 0 && std::fabs(v0) > 1.5f && E.state() == ElevatorSystem::State::Fault && E.brakeApplied() && held < 0.01f,
               fmt("failed at %.2f m/s: stopped in %.2f s over %.2f m (%.2f g), state %s (\"%s\"), brake applied %d, car held (%.3f m/s 3 s later)%s", v0, stopT, std::fabs(E.carY() - y0),
                   std::fabs(v0) / std::max(0.01f, stopT) / g, ElevatorSystem::stateName(E.state()), E.faultReason().c_str(), E.brakeApplied(), held, power ? (E.power() ? "" : ", car lights out") : ""));
    };
    if (want("E12")) stopTest("E12", "motor failure at full speed: fault, the brake stops and holds the car", "motor_failure", false);
    if (want("E13")) stopTest("E13", "power loss at full speed: the brake drops, the car stops", "power_loss", true);
    if (want("E14")) {
        Rig R;
        if (fresh(R, "E14")) {
            auto& E = *R.lift;
            E.selectFloor(18);
            R.until([&] { return std::fabs(E.carSpeed()) > 1.9f; }, 30.0f);
            const float v0 = E.carSpeed();
            E.emergencyStop();
            const float te = R.until([&] { return std::fabs(E.carSpeed()) < 0.01f; }, 10.0f);
            R.step(1.0f);
            ElevatorSystem::Target tg;
            tg.kind = 2;
            tg.floor = 3;
            std::string msg;
            const std::string snd = E.use(tg, msg);
            R.step(3.0f);
            record("E14", "emergency stop: stops, stays stopped, car buttons give the alarm", te > 0 && E.state() == ElevatorSystem::State::EmergencyStop && std::fabs(E.carSpeed()) < 0.01f && snd == "alarm",
                   fmt("at %.2f m/s: stopped in %.2f s, state %s; car button -> sound %s, \"%s\"", v0, te, ElevatorSystem::stateName(E.state()), snd.c_str(), msg.c_str()));
        }
    }
    // the player rides the elevator: walks from the ground-floor landing into the car when the doors open, presses the button
    // for floor 10, rides up standing on the moving car floor (a kinematic body), and walks out at floor 10. Run at 60 rendered
    // frames per second (one physics step per frame), at 144 (most frames hold no physics step) and at 30 (two steps a frame):
    // the doors, the car and the player are stepped with the physics, so the ride must be the same.
    auto ride = [&](const char* id, float frameDt) {
        Rig R;
        if (!fresh(R, id)) return;
        auto& E = *R.lift;
        Player P;
        const float cz = 0.5f * (E.doorZ0ForTest() + E.doorZ1ForTest());
        P.init(R.sim->physics(), Vec3(E.doorXForTest() - 2.0f, E.landingY(0) + 0.05f, cz), -1.5707963f);
        const float sea = R.sim->data().terrain.seaLevel;
        PlayerInput cur;
        R.playerStep = [&](float h) { P.fixedUpdate(h, cur, R.sim->physics(), R.sim->terrain(), sea); R.feet = P.feet(); };
        auto frame = [&](const PlayerInput& in) { cur = in; R.stepOnce(frameDt); };
        const int perSec = (int)std::lround(1.0f / frameDt);
        PlayerInput idle, walk;
        walk.forward = 1.0f;
        for (int i = 0; i < perSec / 2; ++i) frame(idle);   // settle on the floor
        ElevatorSystem::Target tg;
        std::string prompt, msg;
        const Vec3 btn(E.doorXForTest() - 0.05f, E.landingY(0) + 1.1f, E.doorZ1ForTest() + 0.3f);
        const bool aimed = E.target(P.eye(), normalize(btn - P.eye()), tg);
        prompt = tg.prompt;
        if (aimed) E.use(tg, msg);
        int n = 0;
        while (E.state() != ElevatorSystem::State::Boarding && n++ < perSec * 10) frame(idle);
        const float x0 = P.feet().x;
        n = 0;
        while (P.feet().x < E.carCentreForTest().x && n++ < perSec * 4) frame(walk);
        for (int i = 0; i < perSec / 3; ++i) frame(idle);
        const bool inCar = E.playerInCar();
        const float walkedIn = P.feet().x - x0;
        const Vec3 panel(E.carCentreForTest().x - 0.72f + 0.06f, E.carY() + 1.15f + 0.25f - 0.1f * 2 - 0.05f, cz + 0.62f - 0.14f + 0.07f * 2 + 0.035f);
        ElevatorSystem::Target pt;
        const bool panelAimed = E.target(P.eye(), normalize(panel - P.eye()), pt);
        if (panelAimed) E.use(pt, msg);
        float maxGap = 0, carY0 = E.carY();
        n = 0;
        while (!(E.state() == ElevatorSystem::State::Boarding && E.currentFloor() == pt.floor) && n++ < perSec * 60) {
            frame(idle);
            if (E.state() == ElevatorSystem::State::Moving || E.state() == ElevatorSystem::State::Approaching) {
                maxGap = std::max(maxGap, std::fabs(P.feet().y - E.carY()));
            }
        }
        const float rode = E.carY() - carY0;
        const float feetVsFloor = P.feet().y - E.carY();
        n = 0;
        PlayerInput back;
        back.forward = -1.0f;
        while (P.feet().x > E.doorXForTest() - 1.0f && n++ < perSec * 5) frame(back);
        for (int i = 0; i < perSec / 3; ++i) frame(idle);
        const float outY = P.feet().y;
        R.playerStep = nullptr;
        P.shutdown();
        record(id, fmt("the player calls the car, walks in, presses 10, rides, walks out (%d rendered fps)", perSec).c_str(),
               aimed && inCar && panelAimed && pt.floor == 10 && rode > 30.0f && maxGap < 0.15f && std::fabs(outY - E.landingY(10)) < 0.2f,
               fmt("landing prompt \"%s\"; walked %.2f m into the car (in car %d); panel button under the crosshair: \"%s\" (floor %d); rode %.2f m, feet within %.3f m of the car floor "
                   "while moving (%.3f m at arrival); walked out at %.2f m (floor 10 landing %.2f m)",
                   prompt.c_str(), walkedIn, inCar, pt.prompt.c_str(), pt.floor, rode, maxGap, feetVsFloor, outY, E.landingY(10)));
    };
    if (want("E19")) ride("E19", 1.0f / 60.0f);
    if (want("E20")) { ride("E20a", 1.0f / 144.0f); ride("E20b", 1.0f / 30.0f); }
    if (want("E21")) {
        // a landing door destroyed: the interlock can never close again - the elevator goes out of service (no endless wait),
        // the landings say so
        Rig R;
        if (fresh(R, "E21")) {
            auto& E = *R.lift;
            E.teleportCar(5);
            R.step(1.0f);
            const uint32_t ld = E.landingDoor(8);
            Door* d = R.doors->doorMut(ld);
            if (d) R.doors->onExplosion(d->hinge + d->normal * -1.0f + Vec3(0, 1.0f, 0), 3.0f, 6.0f);
            E.callAt(12);
            R.step(3.0f);
            ElevatorSystem::Target tg;
            tg.kind = 1;
            tg.floor = 2;
            std::string msg;
            const std::string snd = E.use(tg, msg);
            std::string broken;
            for (int f = 0; f < E.floors(); ++f) if (const Door* x = R.doors->door(E.landingDoor(f))) if (x->broken) broken += std::to_string(f) + " ";
            record("E21", "a landing door blown off: out of service with a reason, not an endless wait", d && d->broken && E.state() == ElevatorSystem::State::Fault && snd == "door_locked",
                   fmt("a blast at the floor-8 landing door broke the landing doors of floors %s; state %s (\"%s\"); a landing button now: \"%s\"", broken.c_str(),
                       ElevatorSystem::stateName(E.state()), E.faultReason().c_str(), msg.c_str()));
        }
    }
    if (want("E22")) {
        // nobody stays trapped: (a) a power cut between floors - the alarm brings a rescue run to the nearest floor and the doors
        // open; (b) the car held by its safety gear between floors - the roof hatch; (c) at a floor - the doors are released
        std::string d;
        bool ok = true;
        {
            Rig R;
            if (fresh(R, "E22a")) {
                auto& E = *R.lift;
                E.selectFloor(9);
                R.until([&] { return std::fabs(E.carY() - E.landingY(4)) < 1.2f && std::fabs(E.landingY(4) - E.carY()) > 0.6f; }, 30.0f);
                E.setPower(false);
                R.until([&] { return std::fabs(E.carSpeed()) < 0.01f; }, 10.0f);
                const float off = E.carY() - E.landingY(E.currentFloor());
                ElevatorSystem::Target tg; tg.kind = 2; tg.floor = 0;
                std::string msg;
                E.use(tg, msg);
                const float t = R.until([&] { return E.carDoorOpen(); }, 30.0f);
                ok = ok && t > 0 && std::fabs(E.carY() - E.landingY(E.currentFloor())) < 0.02f;
                d += fmt("(a) power cut %.2f m from floor %d: \"%s\" -> doors open after %.1f s at %.3f m from the sill; ", off, E.currentFloor(), msg.c_str(), t,
                         E.carY() - E.landingY(E.currentFloor()));
            }
        }
        {
            Rig R;
            if (fresh(R, "E22b")) {
                auto& E = *R.lift;
                E.teleportCar(7);
                R.step(0.5f);
                E.selectFloor(12);
                R.until([&] { return std::fabs(E.carSpeed()) > 1.5f && std::fabs(E.carY() - E.landingY(E.currentFloor())) > 1.0f; }, 30.0f);
                E.tripGovernor();
                R.until([&] { return std::fabs(E.carSpeed()) < 0.01f; }, 10.0f);
                ElevatorSystem::Target tg; tg.kind = 2; tg.floor = 0;
                std::string msg;
                const std::string snd = E.use(tg, msg);
                const Vec3 ex = E.hatchExit();
                ok = ok && snd == "hatch" && std::fabs(ex.y - 0.05f - E.landingY(E.currentFloor())) < 0.01f;
                d += fmt("(b) held by the safety gear %.2f m from floor %d: \"%s\" (sound %s), exit at the floor-%d landing; ", E.carY() - E.landingY(E.currentFloor()),
                         E.currentFloor(), msg.c_str(), snd.c_str(), E.currentFloor());
            }
        }
        {
            Rig R;
            if (fresh(R, "E22c")) {
                auto& E = *R.lift;
                E.emergencyStop();
                R.step(0.5f);
                ElevatorSystem::Target tg; tg.kind = 2; tg.floor = 5;
                std::string msg;
                E.use(tg, msg);
                const float t = R.until([&] { return E.carDoorOpen(); }, 10.0f);
                ok = ok && t > 0;
                d += fmt("(c) stopped at the ground floor: \"%s\" -> doors open after %.1f s", msg.c_str(), t);
            }
        }
        record("E22", "nobody stays trapped: rescue run, roof hatch, door release", ok, d);
    }
    if (want("E15")) {
        Rig R;
        if (fresh(R, "E15")) {
            auto& E = *R.lift;
            // traction limit: an overloaded car (2000 kg on board) against a counterweight far too light: the brake holds the
            // sheave, but the tension ratio is beyond what the grooves can grip - the ropes slide over the held sheave, the
            // car runs away downwards, the governor trips and the safety gear stops it
            E.teleportCar(10);
            R.step(0.5f);
            const float th0 = E.sheaveAngle(), y0 = E.carY();
            E.setCounterweight(700.0f);
            E.setCarLoad(2000.0f);
            float vmin = 0;
            bool slipped = false;
            R.until([&] { vmin = std::min(vmin, E.carSpeed()); slipped = slipped || E.slipping(); return E.safetyEngaged() && std::fabs(E.carSpeed()) < 0.01f; }, 15.0f);
            R.step(1.0f);
            const float sheaveMoved = std::fabs(E.sheaveAngle() - th0) * 0.32f;
            record("E15", "traction lost: overloaded car, light counterweight - ropes slide over the braked sheave", slipped && E.governorTripped() && E.safetyEngaged() && sheaveMoved < 0.2f,
                   fmt("ropes slipped %d, sheave turned %.2f m at its rim while the car ran %.2f m down at up to %.2f m/s; governor %d, safety gear %d, car held at %.2f m",
                       slipped, sheaveMoved, y0 - E.carY(), -vmin, E.governorTripped(), E.safetyEngaged(), E.carY()));
        }
    }
    if (want("E16")) {
        // destruction meets the elevator: debris in the shaft above the car; the machine-room floor destroyed
        Rig R;
        if (fresh(R, "E16")) {
            auto& E = *R.lift;
            // a slab of rubble across the shaft at floor 8 (placed as world voxels, as a collapse would leave them)
            VoxelWorld& vw = R.sim->voxels();
            const int y = (int)std::floor((E.landingY(8) + 1.0f) / VS);
            int placed = 0;
            const uint8_t rubble = 1;
            const int cx = (int)std::floor(E.carCentreForTest().x / VS), cz = (int)std::floor(E.carCentreForTest().z / VS);
            for (int z = cz - 6; z <= cz + 6; ++z)
                for (int x = cx - 5; x <= cx + 5; ++x)
                    if (!vw.get(x, y, z)) { vw.set(x, y, z, rubble); ++placed; }
            E.selectFloor(12);
            R.until([&] { return E.state() == ElevatorSystem::State::Fault; }, 40.0f);
            const float stopY = E.carY();
            const bool stoppedBelow = stopY + 2.6f < (float)(y + 1) * VS + 0.3f;
            record("E16", "debris in the shaft: the car stops on it and goes out of service", E.state() == ElevatorSystem::State::Fault && stoppedBelow,
                   fmt("%d rubble voxels at %.2f m; car stopped with its top at %.2f m, impact %.2f m/s; fault \"%s\"", placed, y * VS, stopY + 2.5f, E.impactSpeed(), E.faultReason().c_str()));
            for (int z = cz - 6; z <= cz + 6; ++z)
                for (int x = cx - 5; x <= cx + 5; ++x)
                    if (vw.get(x, y, z) == rubble) vw.set(x, y, z, 0);
            (void)placed;
        }
    }
    if (want("E17")) {
        Rig R;
        if (fresh(R, "E17")) {
            auto& E = *R.lift;
            E.teleportCar(10);
            R.step(1.0f);
            // destroy the machine-room floor under the machine (as a collapse of the penthouse would)
            const uint64_t removed = (uint64_t)R.sim->destruction().carve(E.machinePosForTest() - Vec3(0, 0.1f, 0), 1.4f, 50.0f, false);
            R.until([&] { return E.machineFell(); }, 3.0f);
            R.until([&] { return E.safetyEngaged() && std::fabs(E.carSpeed()) < 0.01f; }, 20.0f);
            R.step(2.0f);
            record("E17", "the machine-room floor is destroyed: the machine falls, ropes slack, safety gear holds the car", E.machineFell() && E.intactRopes() == 0 && E.safetyEngaged() &&
                                                                                                                                E.carY() > E.landingY(0) + 1.0f,
                   fmt("%llu voxels carved under the machine; machine fell %d, ropes carrying %d, governor %d, safety gear %d, car held at %.2f m; fault \"%s\"", (unsigned long long)removed,
                       E.machineFell(), E.intactRopes(), E.governorTripped(), E.safetyEngaged(), E.carY(), E.faultReason().c_str()));
        }
    }
    if (want("E18")) {
        // smoke in the shaft: dust released on the ground floor in front of an open landing door rises into the shaft; with the
        // landing door closed much less gets in
        auto run = [&](bool open, double& inShaft) {
            Rig R;
            if (!fresh(R, open ? "E18o" : "E18c")) return false;
            auto& E = *R.lift;
            if (open) {
                E.callAt(0);
                R.until([&] { return E.state() == ElevatorSystem::State::Boarding; }, 10.0f);
            }
            const Vec3 src(E.doorXForTest() - 1.2f, E.landingY(0) + 1.0f, 0.5f * (E.doorZ0ForTest() + E.doorZ1ForTest()));
            for (int i = 0; i < 40; ++i) {
                R.sim->volumeSmoke().emit(SmokeKind::ConcreteDust, src, 1.5f, 0.8f, Vec3(1.0f, 0.4f, 0.0f), 60.0f);
                R.step(0.1f);
            }
            R.step(6.0f);
            inShaft = R.sim->volumeSmoke().massIn(E.shaftMinForTest() + Vec3(0, 0.0f, 0), E.shaftMaxForTest());
            return true;
        };
        double mOpen = 0, mClosed = 0;
        if (run(true, mOpen) && run(false, mClosed))
            record("E18", "smoke enters the shaft through an open landing door, much less through a closed one", mOpen > 0.5 && mOpen > 3.0 * mClosed,
                   fmt("smoke in the shaft after 10 s: door open %.2f, door closed %.2f density-m^3", mOpen, mClosed));
    }
    std::printf("=== mechtest: %d passed, %d failed -> %s ===\n", gPass, gFail, gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
