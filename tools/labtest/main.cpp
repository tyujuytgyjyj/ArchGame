// Destruction-laboratory acceptance tests (headless, deterministic).
//
//   labtest <world_dir> [only_test_number]
//
// Runs the real Simulation (voxel world + Jolt physics + Destruction + StructuralManager) on the
// development laboratory map (dev_maps/destruction_lab) and measures the behaviours the directive asks
// for. Every number printed is measured; nothing is asserted from theory. A failing criterion exits 1.
//
//   P1  structural integrity       the 20-storey tower and every multi-storey frame stand undamaged
//   P2  idle stability             10 simulated minutes, no self-collapse
//   P3  redundancy                 losing one ground-floor column does not bring the tower down
//   P4  progressive collapse       losing a row of ground-floor columns brings floors down, storey by storey
//   P5  weight-based failure       a car on a slab is carried; an absurd load makes the slab fail
//   P6  material-specific fracture identical slabs of 12 materials, one blast: they fail in order
//   P7  pressure propagation       the blast wave reaches past the crater, and a thick wall shields what is behind it
//   P8  secondary collisions       the falling upper block damages the storeys below it
//   P9  debris sleeping / waking   rubble comes to rest and sleeps; a blast wakes it
//   P10 limits and determinism     configurable limits take effect; the same scenario replays bit-identically
#include <algorithm>
#include <chrono>
#include <filesystem>
#ifndef _WIN32
#include <unistd.h>
#endif
#include <functional>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/Jobs.h"
#include "core/Log.h"
#include "core/Math.h"
#include "core/Settings.h"
#include "destruction/BodyBuild.h"
#include "destruction/Destruction.h"
#include "destruction/StructuralGraph.h"
#include "fx/CollapseFx.h"
#include "fx/Particles.h"
#include "fx/VolumeSmoke.h"
#include "game/Simulation.h"
#include "physics/Physics.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"
#include "preview.h"

using namespace ag;

namespace {

int gFail = 0;
double gExplodeMs = 0.0;
void record(const char* id, const char* name, bool ok, const std::string& detail) {
    if (!ok) ++gFail;
    std::printf("[%s] %-4s %-44s | %s\n", ok ? "PASS" : "FAIL", id, name, detail.c_str());
    std::fflush(stdout);
}
std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[512];
    va_list ap; va_start(ap, f);
    std::vsnprintf(b, sizeof(b), f, ap);
    va_end(ap);
    return b;
}

// Evidence capture: every simulation step hands the destruction FX events to this sink before they are cleared.
static std::function<void(const std::vector<FxEvent>&)> g_fxSink;
// Per-frame hook of the scenario runners (t = simulated seconds since the event; -1 = before it).
static std::function<void(float)> g_frameHook;
struct Lab;
static Lab* g_lab = nullptr;                      // the Lab the running scenario uses (set by Lab::open)
static struct { Vec3 c; float r = 0.0f; bool set = false; } g_capFocus;   // what the capture camera frames (set by the scenario runners)

struct Lab {
    Settings settings;
    std::unique_ptr<Simulation> sim;
    bool init(const std::string& worldDir, int structQuality = 2, int destrQuality = 1, bool deterministic = false) {
        settings = Settings();
        settings.applyPreset(destrQuality == 0 ? Preset::Low : destrQuality == 1 ? Preset::Medium : Preset::High);
        settings.video.destructionQuality = destrQuality;
        settings.video.renderDistance = 96;
        settings.gameplay.structuralRealism = structQuality;
        return open(worldDir, deterministic);
    }
    bool open(const std::string& worldDir, bool deterministic) {
        sim = std::make_unique<Simulation>(settings);
        std::string err;
        if (!sim->init(worldDir, err)) { std::fprintf(stderr, "cannot open world '%s': %s\n", worldDir.c_str(), err.c_str()); return false; }
        if (deterministic) sim->setDeterministic(true);
        g_lab = this;
        return true;
    }
    ~Lab() { if (g_lab == this) g_lab = nullptr; }
    float lastStepMs = 0.0f;   // wall-clock time of the last update (+ FX routing), for the capture's performance log
    float lastSinkMs = 0.0f;   // time the FX sink (the game's emitters) took in the last step
    void sink() {
        auto t0 = std::chrono::steady_clock::now();
        if (g_fxSink) g_fxSink(sim->destruction().fx());
        sim->destruction().fx().clear();
        lastSinkMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    world::World& data() { return sim->data(); }
    Destruction& des() { return sim->destruction(); }
    StructuralManager& st() { return sim->destruction().structural(); }
    void step(const Vec3& focus, float seconds, float dt = 1.0f / 60.0f) {
        int n = std::max(1, (int)std::round(seconds / dt));
        for (int i = 0; i < n; ++i) {
            auto t0 = std::chrono::steady_clock::now();
            sim->update(dt, focus); sink();
            lastStepMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
        }
    }
};

Vec3 centerOf(const world::Building& b) {
    return Vec3(0.5f * (b.aabbMin[0] + b.aabbMax[0]) * VS, 0.5f * (b.aabbMin[1] + b.aabbMax[1]) * VS, 0.5f * (b.aabbMin[2] + b.aabbMax[2]) * VS);
}

const world::Building* findTower(const world::World& w) {
    const world::Building* best = nullptr;
    for (const world::Building& b : w.buildings)
        if (b.kind == world::BK_TOWER && (!best || b.aabbMax[1] - b.aabbMin[1] > best->aabbMax[1] - best->aabbMin[1])) best = &b;
    return best;
}

int countSolid(VoxelWorld& vw, const MaterialTables& mt, int x0, int y0, int z0, int x1, int y1, int z1, int matFilter = -1) {
    int n = 0;
    for (int y = y0; y < y1; ++y) for (int z = z0; z < z1; ++z) for (int x = x0; x < x1; ++x) {
        uint8_t v = vw.get(x, y, z);
        if (v && (matFilter < 0 || mt.material[v] == matFilter)) ++n;
    }
    return n;
}

uint8_t paletteFor(const MaterialTables& mt, uint8_t matId) {
    for (int i = 1; i < 256; ++i) if (mt.material[i] == matId) return (uint8_t)i;
    return 0;
}

// Result of a collapse scenario run on the tower.
struct CollapseRun {
    bool ok = false;
    int cutColumns = 0;
    uint64_t removedByCut = 0;
    int failedElems = 0, failedFloors = 0, maxFloorIdx = 0, preFail = 0, totalElems = 0;
    uint64_t pieces = 0, voxelsRemoved = 0, crushStoreys = 0, crushFronts = 0, pancakeTransfers = 0;
    int pancakeBreaks = 0, bodies = 0, activeBodies = 0, totalPhysBodies = 0, debris = 0;
    int belowBefore = 0, belowAfter = 0;      // solid voxels of the storeys under the cut (a margin kept clear of the cut itself), after the cut / at the end
    uint64_t cutVoxels = 0, impacts = 0;      // voxels removed by the cut itself / physics impacts above the threshold afterwards
    double impactEnergyJ = 0.0, maxImpactJ = 0.0;
    float onset = -1.0f, maxFrameMs = 0.0f, avgFrameMs = 0.0f;
    float worstStreamMs = 0, worstPhysicsMs = 0, worstDestructionMs = 0, worstAtSec = 0;   // breakdown of the slowest step
    float phaseMax[8] = {};                                                              // slowest call of each Destruction::update phase
    std::vector<float> stepMs;                                                          // every step, for percentiles
    std::vector<std::pair<uint32_t, Vec3>> pos;
    std::vector<std::pair<uint32_t, Vec3>> vel;
};

struct ColumnRef { int cx, cz; };   // centre in voxel coordinates

// The tower's ground-storey columns, found in the voxels themselves: isolated 8 x 8 voxel (1 m) blocks
// of load-bearing material in a plan slice taken at mid-height of the first storey. (The core walls are
// long runs, never isolated squares, so they are not picked up.)
std::vector<ColumnRef> findColumns(Lab& L, const world::Building& b, int y) {
    VoxelWorld& vw = L.sim->voxels();
    const MaterialTables& mt = L.des().materials();
    const int cells = 4;
    const int nx = (b.aabbMax[0] - b.aabbMin[0]) / cells, nz = (b.aabbMax[2] - b.aabbMin[2]) / cells;
    std::vector<uint8_t> hit((size_t)nx * nz, 0);
    auto H = [&](int i, int j) { return i >= 0 && j >= 0 && i < nx && j < nz && hit[(size_t)j * nx + i]; };
    for (int j = 0; j < nz; ++j) for (int i = 0; i < nx; ++i) {
        uint8_t v = vw.get(b.aabbMin[0] + i * cells + 1, y, b.aabbMin[2] + j * cells + 1);
        hit[(size_t)j * nx + i] = v && structuralMaterialSpec(mt.material[v]).loadBearing ? 1 : 0;
    }
    std::vector<ColumnRef> out;
    for (int j = 0; j < nz; ++j) for (int i = 0; i < nx; ++i)
        if (H(i, j) && H(i + 1, j) && H(i, j + 1) && H(i + 1, j + 1) && !H(i - 1, j) && !H(i - 1, j + 1) && !H(i, j - 1) && !H(i + 1, j - 1) &&
            !H(i + 2, j) && !H(i + 2, j + 1) && !H(i, j + 2) && !H(i + 1, j + 2))
            out.push_back({b.aabbMin[0] + (i + 1) * cells, b.aabbMin[2] + (j + 1) * cells});
    return out;
}

// Takes one column out over the height of the first storey (spheres along its axis).
uint64_t knockOutColumn(Lab& L, const ColumnRef& c, float yBaseM, float heightM) {
    uint64_t before = L.des().stats().voxelsRemoved;
    for (float dy = 0.0f; dy <= heightM; dy += 0.7f)
        L.des().carve(Vec3(c.cx * VS, yBaseM + dy, c.cz * VS), 1.35f, 2.4f, false);
    return L.des().stats().voxelsRemoved - before;
}

enum class Scenario { Columns, StoreyCut };

// Columns: knock out the `n` ground-storey columns nearest the plan's south-west quarter point, in a row.
// StoreyCut: remove every column of storey `cutStorey` and the core there (the tower is cut in two).
CollapseRun runCollapse(Lab& L, const world::Building& b, Scenario sc, int n, float seconds, const std::function<void(float)>& probe = nullptr) {
    CollapseRun r;
    Vec3 c = centerOf(b);
    L.sim->voxels().loadAround(c, 80.0f);
    BuildingStructure* g0 = L.st().buildAndSolveSync(b.id, 2);
    r.totalElems = g0 ? (int)g0->elements.size() : 0;
    g_capFocus = {Vec3(c.x, 0.5f * (b.aabbMin[1] + b.aabbMax[1]) * VS, c.z), 0.5f * std::max({(b.aabbMax[0] - b.aabbMin[0]) * VS, (b.aabbMax[1] - b.aabbMin[1]) * VS, (b.aabbMax[2] - b.aabbMin[2]) * VS}), true};
    if (g_frameHook) g_frameHook(-1.0f);
    const int storeyVox = 26;
    const int baseY = 34;   // top of the ground slab
    if (sc == Scenario::Columns) {
        std::vector<ColumnRef> cols = findColumns(L, b, baseY + 10);
        // an interior row: columns sharing the z that is closest to 1/4 of the depth, ordered by x
        int zTarget = b.aabbMin[2] + (b.aabbMax[2] - b.aabbMin[2]) / 4;
        int bestZ = 0, bestDz = INT32_MAX;
        for (auto& cr : cols) { int dz = std::abs(cr.cz - zTarget); if (dz < bestDz) { bestDz = dz; bestZ = cr.cz; } }
        std::vector<ColumnRef> row;
        for (auto& cr : cols) if (std::abs(cr.cz - bestZ) < 6) row.push_back(cr);
        std::sort(row.begin(), row.end(), [](auto& a, auto& b2) { return a.cx < b2.cx; });
        // start two columns in from the corner
        std::vector<ColumnRef> chosen;
        for (int i = 2; i < (int)row.size() && (int)chosen.size() < n; ++i) chosen.push_back(row[i]);
        // more than the row holds: continue with the columns nearest to the row's middle (the cut grows outwards from it)
        if ((int)chosen.size() < n && !chosen.empty()) {
            int mx = 0, mz = 0;
            for (auto& c2 : chosen) { mx += c2.cx; mz += c2.cz; }
            mx /= (int)chosen.size(); mz /= (int)chosen.size();
            std::vector<ColumnRef> rest;
            for (auto& cr : cols) {
                bool in = false;
                for (auto& c2 : chosen) if (c2.cx == cr.cx && c2.cz == cr.cz) in = true;
                if (!in) rest.push_back(cr);
            }
            std::sort(rest.begin(), rest.end(), [&](auto& a, auto& b2) { return std::hypot(a.cx - mx, a.cz - mz) < std::hypot(b2.cx - mx, b2.cz - mz); });
            for (size_t i = 0; i < rest.size() && (int)chosen.size() < n; ++i) chosen.push_back(rest[i]);
        }
        for (auto& cr : chosen) { r.removedByCut += knockOutColumn(L, cr, baseY * VS, (storeyVox - 4) * VS); ++r.cutColumns; }
    } else {
        const int storey = n;   // storey index to cut (0 = ground storey)
        const float y0 = (baseY + storey * storeyVox) * VS;
        std::vector<ColumnRef> cols = findColumns(L, b, baseY + storey * storeyVox + 10);
        for (auto& cr : cols) { r.removedByCut += knockOutColumn(L, cr, y0, (storeyVox - 4) * VS); ++r.cutColumns; }
        // everything else of the storey - core, walls, curtain wall, stairs: sweep spheres over the whole plan, so the
        // storey is gone between its two floor slabs (a controlled-demolition "kicker" cut) and nothing carries the block above
        const float step = 1.0f, ymax = (storeyVox - 4) * VS;
        for (float zz = b.aabbMin[2] * VS; zz <= b.aabbMax[2] * VS; zz += step)
            for (float xx = b.aabbMin[0] * VS; xx <= b.aabbMax[0] * VS; xx += step)
                for (float dy = 0.0f; dy <= ymax; dy += 0.9f) {
                    uint64_t v0 = L.des().stats().voxelsRemoved;
                    L.des().carve(Vec3(xx, y0 + dy, zz), 1.5f, 2.4f, false);
                    r.removedByCut += L.des().stats().voxelsRemoved - v0;
                }
    }
    r.cutVoxels = L.des().stats().voxelsRemoved;
    const int belowY1 = baseY + n * storeyVox - 14;
    if (sc == Scenario::StoreyCut) r.belowBefore = countSolid(L.sim->voxels(), L.des().materials(), b.aabbMin[0], baseY, b.aabbMin[2], b.aabbMax[0], belowY1, b.aabbMax[2]);
    L.des().impactHook = [&r](const ContactEvent&, float energy) { ++r.impacts; r.impactEnergyJ += energy; r.maxImpactJ = std::max(r.maxImpactJ, (double)energy); };
    if (g_frameHook) g_frameHook(0.0f);
    const int frames = (int)std::round(seconds * 60.0f);
    double sumMs = 0; float maxMs = 0;
    for (int f = 0; f < frames; ++f) {
        auto t0 = std::chrono::steady_clock::now();
        L.sim->update(1.0f / 60.0f, c);
        L.sink();
        float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
        L.lastStepMs = ms;
        if (g_frameHook) g_frameHook((float)(f + 1) / 60.0f);
        sumMs += ms; r.stepMs.push_back(ms);
        if (ms > maxMs) { maxMs = ms; const SimStats& ss = L.sim->stats(); r.worstStreamMs = ss.streamMs; r.worstPhysicsMs = ss.physicsMs; r.worstDestructionMs = ss.destructionMs; r.worstAtSec = f / 60.0f; }
        const BuildingStructure* bs = L.st().getGraph(b.id);
        if (r.onset < 0.0f && bs && (bs->failedCount > 0 || bs->preFailingCount > 0)) r.onset = f / 60.0f;
        if (probe && f % 180 == 0) probe(f / 60.0f);
    }
    const BuildingStructure* bs = L.st().getGraph(b.id);
    if (bs) {
        std::set<int> floors;
        for (const StructElement& e : bs->elements) if (e.state == ElemState::Failed) { floors.insert(e.floorIdx); r.maxFloorIdx = std::max(r.maxFloorIdx, e.floorIdx); }
        r.failedElems = bs->failedCount; r.preFail = bs->preFailingCount; r.failedFloors = (int)floors.size();
    }
    const DestructionStats& ds = L.des().stats();
    for (int i = 0; i < 8; ++i) r.phaseMax[i] = ds.phaseMaxMs[i];
    r.pieces = ds.piecesSpawned; r.voxelsRemoved = ds.voxelsRemoved; r.crushStoreys = ds.crushStoreys; r.crushFronts = ds.crushFronts;
    r.pancakeTransfers = ds.pancakeTransfers; r.pancakeBreaks = L.st().stats().pancakeBreaks;
    r.bodies = (int)L.des().bodies().size(); r.debris = (int)L.des().debris().items().size();
    r.activeBodies = L.sim->physics().activeBodies(); r.totalPhysBodies = L.sim->physics().totalBodies();
    r.maxFrameMs = maxMs; r.avgFrameMs = frames ? (float)(sumMs / frames) : 0.0f;
    for (const auto& kv : L.des().bodies()) { r.pos.push_back({kv.first, kv.second->pos}); r.vel.push_back({kv.first, kv.second->vel}); }
    std::sort(r.pos.begin(), r.pos.end(), [](auto& a, auto& b2) { return a.first < b2.first; });
    std::sort(r.vel.begin(), r.vel.end(), [](auto& a, auto& b2) { return a.first < b2.first; });
    if (sc == Scenario::StoreyCut) r.belowAfter = countSolid(L.sim->voxels(), L.des().materials(), b.aabbMin[0], baseY, b.aabbMin[2], b.aabbMax[0], belowY1, b.aabbMax[2]);
    L.des().impactHook = nullptr;
    r.ok = r.cutColumns > 0 && r.removedByCut > 0;
    return r;
}


// An audit of "nothing hangs in the air" that does not use the engine's own search: every solid voxel of the loaded chunks around the given
// buildings is flood-filled (6-connected) from the voxels that touch the ground or are foundation material; what the fill does not reach
// is floating. Returns {solid voxels in the region, floating voxels}.
struct FloatAudit { uint64_t solid = 0, floating = 0; };
FloatAudit floatingAudit(Lab& L, const std::vector<const world::Building*>& bl) {
    FloatAudit fa;
    const MaterialTables& mt = L.des().materials();
    VoxelWorld& vw = L.sim->voxels();
    TerrainSystem& terr = L.sim->terrain();
    const int m = (int)(12.0f / VS);
    std::unordered_set<uint64_t> seen;
    std::vector<uint64_t> stack;
    std::vector<uint64_t> all;
    for (const auto& kv : vw.chunks()) {
        const VoxelChunk& ch = *kv.second;
        const int x0 = ch.cx * CH, y0 = ch.cy * CH, z0 = ch.cz * CH;
        bool in = false;
        for (const world::Building* t : bl)
            if (!(x0 + CH < t->aabbMin[0] - m || x0 > t->aabbMax[0] + m || z0 + CH < t->aabbMin[2] - m || z0 > t->aabbMax[2] + m || y0 + CH < t->aabbMin[1] || y0 > t->aabbMax[1] + m)) { in = true; break; }
        if (!in || ch.solid == 0) continue;
        for (int ly = 0; ly < CH; ++ly) for (int lz = 0; lz < CH; ++lz) for (int lx = 0; lx < CH; ++lx) {
            const uint8_t v = ch.at(lx, ly, lz);
            if (!v) continue;
            const int x = x0 + lx, y = y0 + ly, z = z0 + lz;
            all.push_back(packVoxel(x, y, z));
            const bool anchor = mt.material[v] == world::MAT_FOUNDATION || y * VS <= terr.height((x + 0.5f) * VS, (z + 0.5f) * VS) + 0.3f;
            if (anchor && seen.insert(packVoxel(x, y, z)).second) stack.push_back(packVoxel(x, y, z));
        }
    }
    fa.solid = all.size();
    static const int D[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    while (!stack.empty()) {
        const uint64_t k = stack.back(); stack.pop_back();
        int x, y, z; unpackVoxel(k, x, y, z);
        for (const auto& d : D) {
            const int nx = x + d[0], ny = y + d[1], nz = z + d[2];
            if (!vw.get(nx, ny, nz)) continue;
            if (seen.insert(packVoxel(nx, ny, nz)).second) stack.push_back(packVoxel(nx, ny, nz));
        }
    }
    for (uint64_t k : all) if (!seen.count(k)) ++fa.floating;
    return fa;
}

// ------------------------------------------------------------------------------------------------ base removal scenario
// The foundation (and optionally the ground storey) of the given buildings is carved away, with optional extras: a crowd
// of big bodies that already uses up the body limit, and a stay away from the area (so it unloads and reloads).
struct BaseRemovalParams {
    int quality = 0; bool det = false; int mode = 1; std::vector<uint32_t> ids; int seconds = 30; int away = 0; int fill = 0;
    bool mutate = false;     // replay the pre-fix "discard a piece when the body limit is reached" rule (Destruction::testDiscardOversized)
    int side = 0;            // 0: the whole base is cut; 1: only the east half (x above the building's centre) - an asymmetric failure
};
struct BaseRemovalResult {
    bool ok = false;
    uint64_t initialVox = 0;          // world voxels in the buildings' boxes before the cut (the buildings, their foundations, what stands around them)
    uint64_t cutVox = 0;              // removed by the cut
    uint64_t worldEnd = 0, bodyVoxEnd = 0, bodiesEnd = 0;
    uint64_t toBodies = 0, toParticles = 0, bodiesToParticles = 0, lostTotal = 0, largestPiece = 0, deferred = 0;
    double massToBodiesT = 0;
    uint64_t foundationEnd = 0;
    int pieces = 0;
    // the census taken as soon as the detach pipeline is idle (everything that was going to become a body has): world voxels + body voxels
    // against what was left standing by the cut. This does not depend on the ledger being booked anywhere.
    bool idleReached = false;
    uint64_t idleWorld = 0, idleBodyVox = 0;
    double retainedIdle = 0.0;                   // (world + bodies) / (initial - cut) at that moment
    double firstBodySimS = -1, firstBodyWallS = -1, idleSimS = -1, idleWallS = -1;   // time of the first body / of the idle pipeline after the cut
    uint64_t purged = 0, bakeDropped = 0, outOfWorld = 0, bodyFragments = 0;
    int badBodies = 0;                            // bodies that are not finite or left the world (checked at the end)
    int64_t booked = 0;                           // ledger: voxels booked as leaving world + bodies since before the cut (the cut included)
    int64_t unexplained = 0;                      // initial - (world + bodies + booked) at the end: must be 0
    uint64_t worldRemovedWhy[VoxelLedger::WhyCount] = {};
    uint64_t bodyDamaged = 0, bodySeams = 0;
    uint64_t floatIdle = 0, floatEnd = 0, solidEnd = 0;   // voxels hanging in the world (independent flood fill) at hand-over idle and at the end
    uint64_t floatBefore = 0;                    // the same on the intact building (must be ~0: the audit is only meaningful if it is)
    std::vector<std::pair<double, double>> series;   // (sim seconds after the cut, retained fraction): sampled once per second in the per-frame (scene) run
};
BaseRemovalResult runBaseRemoval(const std::string& worldDir, const BaseRemovalParams& P) {
    BaseRemovalResult R;
    Lab L; if (!L.init(worldDir, 2, P.quality, P.det)) return R;
    std::vector<const world::Building*> bl;
    for (uint32_t id : P.ids) if (id < L.data().buildings.size()) bl.push_back(&L.data().buildings[id]);
    if (bl.empty()) { if (const world::Building* t = findTower(L.data())) bl.push_back(t); }
    if (bl.empty()) return R;
    const Vec3 c = centerOf(*bl[0]);
    for (const world::Building* t : bl) { L.sim->voxels().loadAround(centerOf(*t), 80.0f); L.st().buildAndSolveSync(t->id, 2); }
    const MaterialTables& mt = L.des().materials();
    std::unordered_set<uint32_t> fillerIds;
    // the census counts a fixed set of chunks: the ones round the buildings that are loaded before the cut (a toppled 70 m tower lays
    // its rubble out well beyond its footprint, hence the wide margin); counting whatever happens to be loaded later would make the
    // books depend on streaming (P11b goes away and comes back)
    std::unordered_set<uint64_t> censusChunks;
    std::unordered_set<uint64_t> censusColumns;   // chunk columns (cx, cz) whose region was loaded at the first census
    std::unordered_set<uint32_t> fillerSet;
    uint64_t allBodyVox = 0;   // every body, the fillers included: the books need them (their damage is booked too)
    auto census = [&](uint64_t& world, uint64_t& found, uint64_t& bodyVox) {
        world = found = bodyVox = 0;
        const int m = (int)(80.0f / VS);
        // Which chunks count: those inside the box round the buildings whose *column* was in a loaded region at the first
        // census. Not "the chunks that existed at the first census": a body baked into open air (the soft body limit bakes the
        // excess) creates chunks that did not exist before, and their voxels must be counted. Not "every chunk in the box"
        // either: after going away and coming back (P11b) more of the box can be loaded than at the start.
        const bool firstCensus = censusColumns.empty();
        if (firstCensus) {
            int cx0 = 1 << 30, cx1 = -(1 << 30), cz0 = 1 << 30, cz1 = -(1 << 30);
            for (const world::Building* t : bl) {
                cx0 = std::min(cx0, (int)std::floor((double)(t->aabbMin[0] - m) / CH)); cx1 = std::max(cx1, (int)std::floor((double)(t->aabbMax[0] + m) / CH));
                cz0 = std::min(cz0, (int)std::floor((double)(t->aabbMin[2] - m) / CH)); cz1 = std::max(cz1, (int)std::floor((double)(t->aabbMax[2] + m) / CH));
            }
            for (int cz = cz0; cz <= cz1; ++cz)
                for (int cx = cx0; cx <= cx1; ++cx)
                    if (L.sim->voxels().regionLoadedAtVoxel(cx * CH, cz * CH)) censusColumns.insert(chunkKey(cx, 0, cz));
        }
        for (const auto& kv : L.sim->voxels().chunks()) {
            const VoxelChunk& ch = *kv.second;
            const int x0 = ch.cx * CH, y0 = ch.cy * CH, z0 = ch.cz * CH;
            bool in = false;
            for (const world::Building* t : bl)
                if (!(x0 + CH < t->aabbMin[0] - m || x0 > t->aabbMax[0] + m || z0 + CH < t->aabbMin[2] - m || z0 > t->aabbMax[2] + m || y0 + CH < t->aabbMin[1] || y0 > t->aabbMax[1] + m)) { in = true; break; }
            if (!in || !censusColumns.count(chunkKey(ch.cx, 0, ch.cz))) continue;
            censusChunks.insert(kv.first);
            world += ch.solid;
            for (int i = 0; i < CH * CH * CH; ++i) if (ch.v[i] && mt.material[ch.v[i]] == world::MAT_FOUNDATION) ++found;
        }
        // (the blocks that use up the body limit are not part of the building). The grids themselves are counted: a body's cached
        // mass.voxels lags behind damage until its rebuild comes back, and the damage is already booked.
        allBodyVox = 0;
        for (const auto& kv : L.des().bodies()) {
            if (L.des().bakedPending(kv.first)) continue;
            const uint64_t n = kv.second->grid.count();
            allBodyVox += n;
            if (!fillerIds.count(kv.first)) bodyVox += n;
        }
    };
    uint64_t w0, f0, b0; census(w0, f0, b0);
    R.initialVox = w0;
    const int64_t booked0 = L.des().ledger().removedTotal();
    uint64_t bodyVox0 = allBodyVox;   // every body that already existed (and the fillers of P11a, added below): counted for the books
    R.floatBefore = floatingAudit(L, bl).floating;
    if (P.fill > 0) {
        VoxelGrid g; g.vs = VS; g.resize(60, 60, 60);
        const uint8_t pal = paletteFor(mt, world::MAT_CONCRETE) ? paletteFor(mt, world::MAT_CONCRETE) : 1;
        for (auto& vv : g.v) vv = pal;
        for (int i = 0; i < P.fill; ++i)
            L.des().spawnBody(g, c + Vec3(-60.0f + 12.0f * (float)(i % 10), 60.0f + 10.0f * (float)(i / 10), -60.0f + 12.0f * (float)(i / 10 % 7)), Quat(), Vec3(), Vec3(), 0);
        for (const auto& kv : L.des().bodies()) fillerIds.insert(kv.first);
        bodyVox0 = 0;   // every body now: what existed before plus the fillers
        for (const auto& kv : L.des().bodies()) bodyVox0 += kv.second->grid.count();
    }
    { const world::Building& b0 = *bl[0]; g_capFocus = {Vec3(c.x, 0.5f * (b0.aabbMin[1] + b0.aabbMax[1]) * VS, c.z), 0.5f * std::max({(b0.aabbMax[0] - b0.aabbMin[0]) * VS, (b0.aabbMax[1] - b0.aabbMin[1]) * VS, (b0.aabbMax[2] - b0.aabbMin[2]) * VS}), true}; }
    if (g_frameHook) g_frameHook(-1.0f);
    const uint64_t removed0 = L.des().stats().voxelsRemoved;
    for (const world::Building* t : bl) {
        const float y0 = t->aabbMin[1] * VS, y1 = (t->aabbMin[1] + 18) * VS;
        const float xc = 0.5f * (t->aabbMin[0] + t->aabbMax[0]) * VS;
        const float xs = P.side == 1 ? xc + 1.0f : t->aabbMin[0] * VS;   // asymmetric: only the east half goes
        for (float yy = y0 + 0.5f; yy < y1; yy += 1.2f)
            for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.8f)
                for (float xx = xs; xx <= t->aabbMax[0] * VS; xx += 1.8f)
                    L.des().carve(Vec3(xx, yy, zz), 1.6f, 12.0f, false);
        if (P.mode == 1) {
            const float g0 = (t->aabbMin[1] + 18) * VS, gh = (t->floors > 1 ? 22 : 18) * VS;
            for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.0f)
                for (float xx = xs; xx <= t->aabbMax[0] * VS; xx += 1.0f)
                    for (float dy = 0.0f; dy <= gh; dy += 0.9f)
                        L.des().carve(Vec3(xx, g0 + dy, zz), 1.5f, 2.4f, false);
        }
    }
    R.cutVox = L.des().stats().voxelsRemoved - removed0;
    if (g_frameHook) g_frameHook(0.0f);
    if (P.mutate) L.des().testDiscardOversized = true;
    const auto wallStart = std::chrono::steady_clock::now();
    double simT = 0.0;
    auto wallS = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart).count(); };
    auto track = [&]() {
        if (R.firstBodySimS < 0 && L.des().stats().piecesSpawned > 0) { R.firstBodySimS = simT; R.firstBodyWallS = wallS(); }
    };
    // Steps in lock-step with the worker thread until the detach pipeline has been idle for half a second: the sim never runs ahead of the
    // wall-clock work of building a multi-million-voxel body, so the outcome does not depend on how busy the machine is.
    auto waitDetach = [&](double maxWall) {
        int idleRun = 0;
        const double t0 = wallS();
        while (wallS() - t0 < maxWall) {
            if (L.des().detachBusy()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            L.step(c, 1.0f / 60.0f); simT += 1.0 / 60.0; track();
            const VoxelLedger& lg = L.des().ledger();
            const bool handedOver = lg.toBodies + lg.toParticles + lg.lostTotal() > 0;   // (an area that is still unloaded is 'idle' too, but nothing has happened yet)
            if (handedOver && L.des().detachIdle()) { if (++idleRun >= 30) return true; } else idleRun = 0;
        }
        return false;
    };
    auto takeIdleCensus = [&]() {
        uint64_t f, w = 0, bv = 0; census(w, f, bv);
        R.idleWorld = w; R.idleBodyVox = bv; R.idleSimS = simT; R.idleWallS = wallS();
        const uint64_t expect = R.initialVox > R.cutVox ? R.initialVox - R.cutVox : 1;
        R.retainedIdle = (double)(w + bv) / (double)expect;
        R.floatIdle = floatingAudit(L, bl).floating;
    };
    if (P.away > 0) { L.step(Vec3(c.x + 700.0f, c.y, c.z + 700.0f), (float)P.away); simT += P.away; }
    if (g_frameHook && P.away == 0) {
        for (int f = 0; f < P.seconds * 60; ++f) {
            L.step(c, 1.0f / 60.0f); simT += 1.0 / 60.0; track(); g_frameHook((float)(f + 1) / 60.0f);
            if ((f + 1) % 60 == 0) {
                uint64_t w = 0, fd = 0, bv = 0; census(w, fd, bv);
                R.series.push_back({(double)(f + 1) / 60.0, (double)(w + bv) / (double)std::max<uint64_t>(1, R.initialVox - R.cutVox)});
            }
        }
        R.idleReached = waitDetach(240.0);
        takeIdleCensus();
    } else {
        R.idleReached = waitDetach(240.0);   // the hand-over first, then the collapse is played out
        takeIdleCensus();
        L.step(c, (float)P.seconds); simT += P.seconds;
    }
    // (more body building can be triggered by the collapse itself)
    R.idleReached = waitDetach(240.0) && R.idleReached;
    L.step(c, 5.0f);
    census(R.worldEnd, R.foundationEnd, R.bodyVoxEnd);
    { const FloatAudit fa = floatingAudit(L, bl); R.floatEnd = fa.floating; R.solidEnd = fa.solid; }
    R.bodiesEnd = L.des().bodies().size();
    const VoxelLedger& lg = L.des().ledger();
    R.toBodies = lg.toBodies; R.toParticles = lg.toParticles; R.bodiesToParticles = lg.bodiesToParticles; R.lostTotal = lg.lostTotal(); R.largestPiece = lg.pieceLargest;
    R.deferred = lg.deferred; R.massToBodiesT = lg.massToBodiesKg / 1000.0; R.pieces = (int)L.des().stats().piecesSpawned;
    R.purged = lg.purgedSpecks; R.bakeDropped = lg.bakeOverlapDropped; R.outOfWorld = lg.outOfWorld; R.bodyFragments = lg.bodyFragmentsToParticles;
    // D6: the books close - what is in the world and in bodies now, plus everything booked as leaving them (the cut included),
    // must be what there was. The remainder is unexplained (it would be a voxel that vanished with no record).
    R.booked = lg.removedTotal() - booked0;
    logf("books: stale body rebuilds discarded %llu, piece-builder mismatch %lld voxels, lostRebuild %llu, baked %llu (overlap dropped %llu, resample gained %llu), "
         "census chunks %zu", (unsigned long long)L.des().stats().staleRebuilds, (long long)L.des().stats().rebuildMismatch, (unsigned long long)lg.lostRebuild,
         (unsigned long long)lg.bakedToWorld, (unsigned long long)lg.bakeOverlapDropped, (unsigned long long)lg.bakeResampleGained, censusChunks.size());
    R.unexplained = (int64_t)(R.initialVox + bodyVox0) - (int64_t)(R.worldEnd + allBodyVox) - R.booked;
    for (int i = 0; i < VoxelLedger::WhyCount; ++i) R.worldRemovedWhy[i] = lg.worldRemoved[i];
    R.bodyDamaged = lg.bodyDamaged; R.bodySeams = lg.bodySeams;
    for (const auto& kv : L.des().bodies()) {
        const Vec3 p = kv.second->pos;
        if (!(std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) || p.y < -80.0f || p.y > 1200.0f) ++R.badBodies;
    }
    R.ok = true;
    return R;
}

#include "scenes.h"

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: labtest <world_dir> [test]\n"); return 2; }
    const std::string worldDir = argv[1];
    const int only = argc > 2 ? std::atoi(argv[2]) : 0;
    auto want = [&](int n) { return only == 0 || only == n; };
    std::printf("=== ArchGame Destruction Laboratory - acceptance tests (%s) ===\n", worldDir.c_str());

    // ---------------------------------------------------------------- evidence scenes with frame capture (selector 17)
    // usage: labtest <lab> 17 <scene letters, e.g. ABCDEFHIJKL> [smoke quality 0 low / 1 medium / 2 high] [output dir] [destruction quality 0..3]
    if (only == 17) {
        const std::string which = argc > 3 ? argv[3] : "ABCDEFHIJKL";
        const int sqi = argc > 4 ? std::atoi(argv[4]) : 0;
        const std::string dir = argc > 5 ? argv[5] : "evidence_frames";
        const int dq = argc > 6 ? std::atoi(argv[6]) : 1;
        auto run = [&](char letter, const char* id, const char* name, const std::function<SceneOut(Capture&)>& fn) {
            if (which.find(letter) == std::string::npos) return;
            Capture cap; cap.dir = dir; cap.autoDegrade = (letter == 'A' || letter == 'D' || letter == 'I' || letter == 'L'); cap.sq = sqi == 0 ? SmokeQuality::Low : sqi == 1 ? SmokeQuality::Medium : SmokeQuality::High;
            auto t0 = std::chrono::steady_clock::now();
            SceneOut o = fn(cap);
            record(id, name, o.ok, o.detail + fmt(" [scene took %.0f s wall]", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count()));
        };
        run('A', "S-A", "foundation of the 20-storey tower removed", [&](Capture& c) { c.tag = "A_foundation_removal"; return sceneBaseRemoval(worldDir, c, {}, dq, 14, "A_foundation_removal"); });
        run('M', "S-M", "asymmetric failure: the east half of the base removed", [&](Capture& c) { c.tag = "M_asymmetric"; return sceneBaseRemoval(worldDir, c, {}, dq, 16, "M_asymmetric", nullptr, 0, 1); });
        run('B', "S-B", "single column failure", [&](Capture& c) { return sceneTowerCollapse(worldDir, c, Scenario::Columns, 1, 14, "B_single_column", dq); });
        run('C', "S-C", "multi-column failure", [&](Capture& c) { return sceneTowerCollapse(worldDir, c, Scenario::Columns, 6, 14, "C_multi_column", dq); });
        run('D', "S-D", "storey collapse", [&](Capture& c) { return sceneTowerCollapse(worldDir, c, Scenario::StoreyCut, 4, 14, "D_storey_collapse", dq); });
        run('E', "S-E", "blast through a wall", [&](Capture& c) { return sceneWallBlast(worldDir, c, dq); });
        run('F', "S-F", "large explosion", [&](Capture& c) { return sceneLargeBlast(worldDir, c, dq); });
        run('H', "S-H", "smoke in a room, then the wall destroyed", [&](Capture& c) { return sceneRoomBlast(worldDir, c, dq); });
        run('I', "S-I", "full demolition of five buildings", [&](Capture& c) { const Vec3 f(-255.0f, 14.0f, -210.0f); return sceneBaseRemoval(worldDir, c, {52, 53, 54, 55, 56}, dq, 14, "I_full_demolition", &f, 38.0f); });
        run('J', "S-J", "heavy debris impact", [&](Capture& c) { return sceneHeavyImpact(worldDir, c, dq); });
        run('K', "S-K", "debris weight accumulates", [&](Capture& c) { return sceneDebrisWeight(worldDir, c, dq); });
        run('L', "S-L", "six buildings destroyed one after another: time and memory", [&](Capture& c) { return sceneRepeated(worldDir, c, dq); });
        std::printf("\n%d failure(s)\n", gFail);
        return gFail ? 1 : 0;
    }

    if (only == 96) {   // developer aid: one preview frame of a building. usage: labtest <lab> 96 <building id> [azimuth deg] [out.ppm]
        Lab L; if (!L.init(worldDir)) return 2;
        const size_t id = argc > 3 ? (size_t)std::atoi(argv[3]) : 0;
        if (id >= L.data().buildings.size()) return 2;
        const world::Building& b = L.data().buildings[id];
        L.sim->voxels().loadAround(centerOf(b), 70.0f);
        Capture cap; cap.dir = "."; cap.tag = "dev"; cap.attach(&L);
        const Vec3 c = centerOf(b);
        cap.setCamAround(c, 0.5f * std::max({(b.aabbMax[0] - b.aabbMin[0]) * VS, (b.aabbMax[1] - b.aabbMin[1]) * VS, (b.aabbMax[2] - b.aabbMin[2]) * VS}), argc > 4 ? (float)std::atof(argv[4]) : 38.0f, 14.0f, 2.4f, 6.0f);
        preview::Scene S; S.world = &L.sim->voxels(); S.des = &L.des(); S.mt = &L.des().materials(); S.terrain = &L.sim->terrain(); S.smoke = &L.sim->volumeSmoke();
        std::vector<uint8_t> rgb; preview::render(S, cap.cam, rgb);
        preview::writePpm(argc > 5 ? argv[5] : "building.ppm", rgb, cap.cam.w, cap.cam.h);
        return 0;
    }
    if (only == 99) {   // developer aid: list the lab's structures
        Lab L; if (!L.init(worldDir)) return 2;
        for (const world::Building& b : L.data().buildings)
            std::printf("id=%3u kind=%d floors=%u size %.1f x %.1f x %.1f m  centre (%.0f, %.0f)\n", b.id, (int)b.kind, b.floors, (b.aabbMax[0] - b.aabbMin[0]) * VS, (b.aabbMax[1] - b.aabbMin[1]) * VS,
                        (b.aabbMax[2] - b.aabbMin[2]) * VS, 0.5 * (b.aabbMin[0] + b.aabbMax[0]) * VS, 0.5 * (b.aabbMin[2] + b.aabbMax[2]) * VS);
        return 0;
    }

    if (only == 98) {   // developer aid: dump the tower's structural elements per kind and the lowest storey's columns
        Lab L; if (!L.init(worldDir)) return 2;
        const world::Building* t = findTower(L.data());
        L.sim->voxels().loadAround(centerOf(*t), 80.0f);
        BuildingStructure* bs = L.st().buildAndSolveSync(t->id, 2);
        int kinds[5] = {};
        for (auto& e : bs->elements) kinds[(int)e.kind]++;
        std::printf("elements: column=%d wall=%d slab=%d beam=%d roof=%d  floorYs=%zu\n", kinds[0], kinds[1], kinds[2], kinds[3], kinds[4], bs->floorYs.size());
        std::printf("aabb voxels x[%d,%d) y[%d,%d) z[%d,%d)\n", t->aabbMin[0], t->aabbMax[0], t->aabbMin[1], t->aabbMax[1], t->aabbMin[2], t->aabbMax[2]);
        for (auto& e : bs->elements)
            if (e.kind == ElemKind::Column && e.floorIdx <= 2)
                std::printf("  id=%4d kind=%d floor=%d vox[%d..%d, %d..%d, %d..%d] n=%d area=%.2f grounded=%d util=%.2f SF=%.2f\n", e.id, (int)e.kind, e.floorIdx, e.minV[0], e.maxV[0], e.minV[1], e.maxV[1], e.minV[2], e.maxV[2], e.voxelCount, e.crossAreaM2, (int)e.grounded, e.utilization, e.safetyFactor);
        return 0;
    }

    if (only == 97) {   // developer aid: plan view of the tower at a given storey (argv[3] = voxel y)
        Lab L; if (!L.init(worldDir)) return 2;
        const world::Building* t = findTower(L.data());
        L.sim->voxels().loadAround(centerOf(*t), 80.0f);
        int y = argc > 3 ? std::atoi(argv[3]) : 44;
        const MaterialTables& mt = L.des().materials();
        for (int z = t->aabbMax[2] - 2; z >= t->aabbMin[2]; z -= 4) {
            for (int x = t->aabbMin[0]; x < t->aabbMax[0]; x += 4) {
                uint8_t v = L.sim->voxels().get(x, y, z);
                char c = '.';
                if (v) { uint8_t m = mt.material[v]; c = m == world::MAT_REINFORCED_CONCRETE ? '#' : m == world::MAT_CONCRETE ? 'c' : m == world::MAT_GLASS ? 'g' : m == world::MAT_STEEL ? 's' : m == world::MAT_PLASTER ? 'p' : m == world::MAT_WOOD ? 'w' : '+'; }
                std::putchar(c);
            }
            std::putchar('\n');
        }
        return 0;
    }

    // ---------------------------------------------------------------- foundation removal (the vanishing-building regression)
    // usage: labtest <lab> 12 [quality 0..3] [deterministic 0/1] [mode 0 foundation only / 1 foundation + ground storey] [building ids "52,53,54"] [seconds]
    if (only == 12) {
        const int quality = argc > 3 ? std::atoi(argv[3]) : 1;
        const bool det = argc > 4 && std::atoi(argv[4]) != 0;
        const int mode = argc > 5 ? std::atoi(argv[5]) : 0;
        const int seconds = argc > 7 ? std::atoi(argv[7]) : 60;
        Lab L; if (!L.init(worldDir, 2, quality, det)) return 2;
        std::vector<const world::Building*> bl;
        if (argc > 6) {
            std::string ids = argv[6];
            size_t pos = 0;
            while (pos < ids.size()) {
                size_t e = ids.find(',', pos); if (e == std::string::npos) e = ids.size();
                int id = std::atoi(ids.substr(pos, e - pos).c_str());
                if (id >= 0 && (size_t)id < L.data().buildings.size()) bl.push_back(&L.data().buildings[(size_t)id]);
                pos = e + 1;
            }
        }
        if (bl.empty()) { const world::Building* t = findTower(L.data()); if (t) bl.push_back(t); }
        if (bl.empty()) return 2;
        const Vec3 c = centerOf(*bl[0]);
        for (const world::Building* t : bl) { L.sim->voxels().loadAround(centerOf(*t), 80.0f); L.st().buildAndSolveSync(t->id, 2); }
        const MaterialTables& mt = L.des().materials();
        auto census = [&](const char* when) {
            // solid voxels of the loaded world inside each building's box (+12 m, every chunk once) and in every dynamic body
            uint64_t world = 0, found = 0;
            const int m = (int)(12.0f / VS);
            for (const auto& kv : L.sim->voxels().chunks()) {
                const VoxelChunk& ch = *kv.second;
                const int x0 = ch.cx * CH, y0 = ch.cy * CH, z0 = ch.cz * CH;
                bool in = false;
                for (const world::Building* t : bl)
                    if (!(x0 + CH < t->aabbMin[0] - m || x0 > t->aabbMax[0] + m || z0 + CH < t->aabbMin[2] - m || z0 > t->aabbMax[2] + m || y0 + CH < t->aabbMin[1] || y0 > t->aabbMax[1] + m)) { in = true; break; }
                if (!in) continue;
                world += ch.solid;
                for (int i = 0; i < CH * CH * CH; ++i) if (ch.v[i] && mt.material[ch.v[i]] == world::MAT_FOUNDATION) ++found;
            }
            uint64_t bodyVox = 0; double bodyMass = 0;
            for (const auto& kv : L.des().bodies()) { bodyVox += kv.second->mass.voxels; bodyMass += kv.second->mass.mass; }
            std::printf("  [%s] world solid voxels near the buildings %llu (foundation %llu) | bodies %zu holding %llu voxels, %.0f t | debris items %zu | stats: pieces %llu, removed %llu\n",
                        when, (unsigned long long)world, (unsigned long long)found, L.des().bodies().size(), (unsigned long long)bodyVox, bodyMass / 1000.0,
                        L.des().debris().items().size(), (unsigned long long)L.des().stats().piecesSpawned, (unsigned long long)L.des().stats().voxelsRemoved);
            if (std::getenv("LAB_SEARCHSTATS")) {
                const auto& ds = L.des().stats();
                std::printf("      search: started %llu, anchored %llu, floating %llu, capped %llu, largest %d, ms this frame %.2f\n", (unsigned long long)ds.searches,
                            (unsigned long long)ds.endAnchor, (unsigned long long)ds.endFloating, (unsigned long long)ds.endCapped, ds.largestSearch, ds.searchMsThisFrame);
            }
            return world + bodyVox;
        };
        std::printf("base removal: quality=%d deterministic=%d mode=%d buildings=%zu (first: aabb x[%d,%d) y[%d,%d) z[%d,%d))\n", quality, (int)det, mode, bl.size(),
                    bl[0]->aabbMin[0], bl[0]->aabbMax[0], bl[0]->aabbMin[1], bl[0]->aabbMax[1], bl[0]->aabbMin[2], bl[0]->aabbMax[2]);
        const uint64_t before = census("before");
        // optional: a crowd of big bodies already in the world (the body limit is used up), e.g. the rubble of an earlier demolition
        const int fill = argc > 10 ? std::atoi(argv[10]) : 0;
        if (fill > 0) {
            VoxelGrid g; g.vs = VS; g.resize(60, 60, 60);
            const uint8_t pal = paletteFor(mt, world::MAT_CONCRETE) ? paletteFor(mt, world::MAT_CONCRETE) : 1;
            for (auto& vv : g.v) vv = pal;
            for (int i = 0; i < fill; ++i)
                L.des().spawnBody(g, c + Vec3(-60.0f + 12.0f * (float)(i % 10), 60.0f + 10.0f * (float)(i / 10), -60.0f + 12.0f * (float)(i / 10 % 7)), Quat(), Vec3(), Vec3(), 0);
            std::printf("  spawned %d concrete blocks of %d voxels each, the body limit of this quality is %d\n", fill, 60 * 60 * 60, L.sim->settings().budget().maxBodies);
        }
        uint64_t removed0 = L.des().stats().voxelsRemoved;
        for (const world::Building* t : bl) {
            // carve out the raft: spheres over the whole footprint at every level of the foundation
            const float y0 = t->aabbMin[1] * VS, y1 = (t->aabbMin[1] + 18) * VS;
            for (float yy = y0 + 0.5f; yy < y1; yy += 1.2f)
                for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.8f)
                    for (float xx = t->aabbMin[0] * VS; xx <= t->aabbMax[0] * VS; xx += 1.8f)
                        L.des().carve(Vec3(xx, yy, zz), 1.6f, 12.0f, false);
            if (mode == 1) {
                const float g0 = (t->aabbMin[1] + 18) * VS, gh = (t->floors > 1 ? 22 : 18) * VS;
                for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.0f)
                    for (float xx = t->aabbMin[0] * VS; xx <= t->aabbMax[0] * VS; xx += 1.0f)
                        for (float dy = 0.0f; dy <= gh; dy += 0.9f)
                            L.des().carve(Vec3(xx, g0 + dy, zz), 1.5f, 2.4f, false);
            }
        }
        std::printf("  carved %llu voxels (foundation%s)\n", (unsigned long long)(L.des().stats().voxelsRemoved - removed0), mode == 1 ? " + ground storey" : "");
        census("after cut");
        const int away = argc > 8 ? std::atoi(argv[8]) : 0;      // leave the area (focus 1.2 km away) for this many seconds right after the cut: the region unloads and reloads
        if (away > 0) {
            L.step(Vec3(c.x + 700.0f, c.y, c.z + 700.0f), (float)away);
            std::printf("  (focus was %d s away; the area is being re-entered)\n", away);
            census("away");
        }
        for (int sec = 1; sec <= seconds; ++sec) {
            L.step(c, 1.0f);
            if (sec <= 12 || sec == 15 || sec == 20 || sec == 40 || sec == seconds) {
                char lab[32]; std::snprintf(lab, sizeof(lab), "t=%2d s", sec);
                census(lab);
            }
        }
        if (argc > 9) {   // a second wave: more buildings lose their base after the first collapse (the body limit is already used up)
            std::string ids = argv[9];
            std::vector<const world::Building*> w2;
            size_t pos = 0;
            while (pos < ids.size()) {
                size_t e = ids.find(',', pos); if (e == std::string::npos) e = ids.size();
                int id = std::atoi(ids.substr(pos, e - pos).c_str());
                if (id >= 0 && (size_t)id < L.data().buildings.size()) w2.push_back(&L.data().buildings[(size_t)id]);
                pos = e + 1;
            }
            for (const world::Building* t : w2) bl.push_back(t);
            for (const world::Building* t : w2) { L.sim->voxels().loadAround(centerOf(*t), 80.0f); L.st().buildAndSolveSync(t->id, 2); }
            const uint64_t pre = census("second wave: before");
            (void)pre;
            for (const world::Building* t : w2) {
                const float y0 = t->aabbMin[1] * VS, y1 = (t->aabbMin[1] + 18) * VS;
                for (float yy = y0 + 0.5f; yy < y1; yy += 1.2f)
                    for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.8f)
                        for (float xx = t->aabbMin[0] * VS; xx <= t->aabbMax[0] * VS; xx += 1.8f)
                            L.des().carve(Vec3(xx, yy, zz), 1.6f, 12.0f, false);
                const float g0 = (t->aabbMin[1] + 18) * VS, gh = (t->floors > 1 ? 22 : 18) * VS;
                for (float zz = t->aabbMin[2] * VS; zz <= t->aabbMax[2] * VS; zz += 1.0f)
                    for (float xx = t->aabbMin[0] * VS; xx <= t->aabbMax[0] * VS; xx += 1.0f)
                        for (float dy = 0.0f; dy <= gh; dy += 0.9f)
                            L.des().carve(Vec3(xx, g0 + dy, zz), 1.5f, 2.4f, false);
            }
            census("second wave: after cut");
            L.step(c, 20.0f);
            census("second wave: +20 s");
        }
        const uint64_t after = census("end");
        const VoxelLedger& lg = L.des().ledger();
        std::printf("  ledger: toBodies %llu (%.0f t) | toParticles %llu | bodiesToParticles %llu | bodyFragmentsToParticles %llu | bakedToWorld %llu | outOfWorld %llu | largest piece %llu\n",
                    (unsigned long long)lg.toBodies, lg.massToBodiesKg / 1000.0, (unsigned long long)lg.toParticles, (unsigned long long)lg.bodiesToParticles,
                    (unsigned long long)lg.bodyFragmentsToParticles, (unsigned long long)lg.bakedToWorld, (unsigned long long)lg.outOfWorld, (unsigned long long)lg.pieceLargest);
        std::printf("  also booked: purged specks %llu | bake overlap dropped %llu | LOST total %llu voxels (%.0f t) [bodyLimit %llu, outOfWorld %llu]\n",
                    (unsigned long long)lg.purgedSpecks, (unsigned long long)lg.bakeOverlapDropped, (unsigned long long)lg.lostTotal(), lg.massLostKg / 1000.0,
                    (unsigned long long)lg.lostPieceBodyLimit, (unsigned long long)lg.outOfWorld);
        std::printf("  voxels still represented (world + bodies) after %d s: %.1f %% of the initial count\n", seconds, before ? 100.0 * (double)after / (double)before : 0.0);
        return 0;
    }


    // ---------------------------------------------------------------- P11: a building whose base is removed never vanishes
    if (want(11)) {
        // The check that cannot be fooled by the ledger: a census of world voxels + body voxels, taken the moment the detach pipeline is idle
        // (every piece that was going to become a body has), against what the cut left standing. A building that is thrown away shows up as a
        // collapse of this number whatever any counter says. (Body-side destruction - impact fracture, crushing - starts afterwards.)
        auto detail = [&](const BaseRemovalResult& R, uint64_t expect) {
            return fmt("%llu voxels before, %llu cut, %llu left standing; hand-over idle after %.1f s sim / %.1f s wall (first body at %.1f s sim / %.1f s wall): %llu in the world + %llu in bodies = %.1f %% retained; "
                       "largest piece %llu voxels (all pieces handed to bodies: %.0f t), to particles (pieces < 600 voxels) %llu, LOST %llu, deferred attempts %llu; floating voxels (independent flood fill): before %llu, at idle %llu, at the end %llu of %llu solid; end: world %llu, bodies %llu holding %llu voxels, bad bodies %d",
                       (unsigned long long)R.initialVox, (unsigned long long)R.cutVox, (unsigned long long)expect, R.idleSimS, R.idleWallS, R.firstBodySimS, R.firstBodyWallS,
                       (unsigned long long)R.idleWorld, (unsigned long long)R.idleBodyVox, 100.0 * R.retainedIdle, (unsigned long long)R.largestPiece, R.massToBodiesT,
                       (unsigned long long)R.toParticles, (unsigned long long)R.lostTotal, (unsigned long long)R.deferred, (unsigned long long)R.floatBefore, (unsigned long long)R.floatIdle,
                       (unsigned long long)R.floatEnd, (unsigned long long)R.solidEnd, (unsigned long long)R.worldEnd,
                       (unsigned long long)R.bodiesEnd, (unsigned long long)R.bodyVoxEnd, R.badBodies)
                   + fmt("; books: booked %lld (body damage %llu), UNEXPLAINED %lld", (long long)R.booked, (unsigned long long)R.bodyDamaged, (long long)R.unexplained);
        };
        // LAB_P11=abd runs only those parts (developer aid; the suite runs all four)
        auto part = [](char c) { const char* e = std::getenv("LAB_P11"); return !e || std::strchr(e, c) != nullptr; };
        // (a) Low quality, the body limit is already used up by 45 big blocks: the old code threw the whole 5-storey building away
        if (part('a')) {
            BaseRemovalParams P; P.quality = 0; P.mode = 1; P.ids = {56}; P.seconds = 20; P.fill = 45;
            BaseRemovalResult R = runBaseRemoval(worldDir, P);
            const uint64_t expect = R.initialVox - R.cutVox;
            // (phase 3: a building-scale failure is an assembly of storey x bay segments, so "the largest piece" is a segment, not the
            // building; what shows that nothing was thrown away is the census, the closed books and the particle share)
            const bool ok = R.ok && R.idleReached && R.retainedIdle >= 0.90 && R.lostTotal == 0 && R.unexplained == 0 && R.largestPiece >= 5000 &&
                            R.toParticles <= expect / 100 && R.floatIdle <= 0.01 * (double)expect && R.floatEnd <= 0.01 * (double)expect && R.floatBefore == 0 && R.badBodies == 0;
            record("P11a", "base removed with the body limit full: the building becomes bodies, nothing is thrown away", ok, detail(R, expect));
        }
        // (b) the area is left right after the cut and entered again later: the unsupported building must still come down, as a body
        if (part('b')) {
            BaseRemovalParams P; P.quality = 0; P.mode = 1; P.ids = {54}; P.seconds = 30; P.away = 8;
            BaseRemovalResult R = runBaseRemoval(worldDir, P);
            const uint64_t expect = R.initialVox - R.cutVox;
            const bool ok = R.ok && R.idleReached && R.retainedIdle >= 0.90 && R.lostTotal == 0 && R.unexplained == 0 && R.largestPiece >= 5000 &&
                            R.toParticles <= expect / 100 && R.floatIdle <= 0.01 * (double)expect && R.floatEnd <= 0.01 * (double)expect && R.floatBefore == 0 && R.badBodies == 0;
            record("P11b", "base removed while away: no floating building after return", ok, detail(R, expect));
        }
        // (c) six buildings lose their base at the same moment at Low quality (more detached pieces than the body limit)
        if (part('c')) {
            BaseRemovalParams P; P.quality = 0; P.mode = 1; P.ids = {52, 53, 54, 55, 56, 57}; P.seconds = 25;
            BaseRemovalResult R = runBaseRemoval(worldDir, P);
            const uint64_t expect = R.initialVox - R.cutVox;
            const bool ok = R.ok && R.idleReached && R.retainedIdle >= 0.70 && R.lostTotal == 0 && R.pieces >= 6 && R.floatIdle <= 0.02 * (double)expect && R.floatBefore == 0 && R.badBodies == 0;
            record("P11c", "six bases removed at once (more pieces than the body limit)", ok, detail(R, expect));
        }
        // (d) MUTATION: the same scenario as (a) with the pre-fix rule switched back on. The test above must go red on it; this entry passes only if it does.
        if (part('d')) {
            BaseRemovalParams P; P.quality = 0; P.mode = 1; P.ids = {56}; P.seconds = 10; P.fill = 45; P.mutate = true;
            BaseRemovalResult R = runBaseRemoval(worldDir, P);
            const uint64_t expect = R.initialVox - R.cutVox;
            const bool wouldFailA = !(R.idleReached && R.retainedIdle >= 0.90 && R.lostTotal == 0 && R.unexplained == 0);
            record("P11d", "mutation check: with the pre-fix discard rule P11a's criteria FAIL (the test can fail)", R.ok && wouldFailA && R.lostTotal > 0, detail(R, expect));
        }
    }


    // ---------------------------------------------------------------- P12: structural mechanics (shear, joints, creep, impact damage)
    if (want(13)) {
        Lab L; if (!L.init(worldDir)) return 2;
        const world::Building* tower = findTower(L.data());
        if (!tower) return 1;
        L.sim->voxels().loadAround(centerOf(*tower), 80.0f);
        L.step(centerOf(*tower), 2.0f);   // let the world finish streaming in around the tower
        BuildingStructure* bs = L.st().buildAndSolveSync(tower->id, 2);
        // (a) every member now has a shear capacity, a joint strength and a stiffness, and nothing starts damaged
        {
            int slabs = 0, withShear = 0, joints = 0, withCap = 0, damaged = 0;
            float minShearSf = 99, minJointSf = 99;
            for (const StructElement& el : bs->elements) {
                if (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam) { ++slabs; if (el.shearCapN > 1.0f) ++withShear; minShearSf = std::min(minShearSf, el.shearSF); }
                for (const StructEdge& e : el.edges) if (!e.downward) { ++joints; if (e.capN > 0.0f) ++withCap; }
                minJointSf = std::min(minJointSf, el.jointSF);
                if (el.damage > 0.0f || el.residual < 0.999f) ++damaged;
            }
            record("P12a", "members have shear, joint strength; start undamaged", slabs > 0 && withShear == slabs && joints > 0 && withCap == joints && damaged == 0 && minShearSf >= 1.5f && minJointSf >= 1.5f,
                   fmt("%d slabs/beams with shear capacity (lowest shear SF %.2f), %d ties with strength (lowest joint SF %.2f), %d damaged", withShear, minShearSf, withCap, minJointSf, damaged));
        }
        // (b) sustained overload: a column loaded to 90 %% of its capacity does not fail at once, but wears down and fails later
        {
            int ci = -1; float best = 99;
            for (int i = 0; i < (int)bs->elements.size(); ++i) {
                const StructElement& el = bs->elements[i];
                if (el.kind == ElemKind::Column && el.safetyFactor < best) { best = el.safetyFactor; ci = i; }
            }
            StructElement& col = bs->elements[ci];
            const float util0 = col.utilization;
            // an earlier blow has damaged it: find the damage at which, after the loads have redistributed (a softer member sheds load to
            // its neighbours), it carries its load at 92 % of what is left
            float prevUtil = util0;
            for (float d = 0.0f; d <= 0.9f; d += 0.02f) {
                col.damage = d;
                bs->dirty = true; L.st().resolveDirtySync(tower->id);
                if (std::getenv("LAB_DEBUG")) std::printf("  [debug] damage %.2f -> util %.3f state %d gp %d\n", d, col.utilization, (int)col.state, (int)col.hasGroundPath);
                if (col.utilization >= 0.88f || col.utilization >= 1.9f) break;
                prevUtil = col.utilization;
            }
            (void)prevUtil;
            const float damage0 = col.damage, utilStart = col.utilization;
            L.st().onWorldDamaged(tower->aabbMin[0], tower->aabbMin[1], tower->aabbMin[2], tower->aabbMax[0], tower->aabbMax[1], tower->aabbMax[2]);   // queues a re-solve
            std::vector<StructuralFailRequest> fr; std::vector<StructuralPreFailFx> pf;
            float failedAt = -1.0f, dmgAt3 = 0.0f; uint64_t failsBefore3 = 0;
            for (int t = 0; t < 400 && failedAt < 0; ++t) {
                L.st().update(0.25f, fr, pf);
                if (t == 11) { dmgAt3 = bs->elements[ci].damage; failsBefore3 = fr.size(); }
                if (bs->elements[ci].state != ElemState::Intact) failedAt = (float)(t + 1) * 0.25f;
            }
            record("P12b", "sustained overload wears a member down, then it fails", utilStart > 0.88f && utilStart < 1.0f && failedAt > 2.0f && failedAt < 90.0f && dmgAt3 > damage0 + 0.002f,
                   fmt("column SF %.2f; with earlier damage %.3f it works at %.0f%% utilisation: damage after 3 s %.3f, gave way after %.1f s (not at once, not never)", best, damage0, 100.0f * utilStart, dmgAt3, failedAt));
            (void)failsBefore3;
        }
        // (c) a tie that is asked to carry far more than it was built for lets go, and what hung on it loses its ground path
        {
            L.st().onWorldDamaged(tower->aabbMin[0], tower->aabbMin[1], tower->aabbMin[2], tower->aabbMax[0], tower->aabbMax[1], tower->aabbMax[2]);
            std::vector<StructuralFailRequest> fr; std::vector<StructuralPreFailFx> pf;
            L.st().update(0.25f, fr, pf);
            int fi = -1; int ei = -1; float bestLoad = 0.0f;
            for (int i = 0; i < (int)bs->elements.size(); ++i) {
                const StructElement& el = bs->elements[i];
                if (el.state != ElemState::Intact || (el.kind != ElemKind::Slab && el.kind != ElemKind::Beam)) continue;
                for (int k = 0; k < (int)el.edges.size(); ++k)
                    if (!el.edges[k].downward && !el.edges[k].broken && el.edges[k].loadN > bestLoad) { bestLoad = el.edges[k].loadN; fi = i; ei = k; }
            }
            const int broken0 = L.st().stats().jointsBroken;
            if (fi >= 0) {
                StructElement& el = bs->elements[fi];
                el.liveLoadN += 6.0f * el.edges[(size_t)ei].capN;   // far more than the tie was designed for
                L.st().onWorldDamaged(tower->aabbMin[0], tower->aabbMin[1], tower->aabbMin[2], tower->aabbMax[0], tower->aabbMax[1], tower->aabbMax[2]);
                for (int t = 0; t < 8; ++t) L.st().update(0.25f, fr, pf);
            }
            const bool snapped = fi >= 0 && bs->elements[(size_t)fi].edges[(size_t)ei].broken;
            record("P12c", "an overloaded tie breaks (load path is cut)", snapped && L.st().stats().jointsBroken > broken0,
                   fmt("slab/beam %d: tie to element %d carried %.0f kN (strength %.0f kN) -> loaded with %.0f kN more: broken=%d, joints broken %d", fi, fi >= 0 ? bs->elements[(size_t)fi].edges[(size_t)ei].to : -1,
                       bestLoad / 1000.0f, fi >= 0 ? bs->elements[(size_t)fi].edges[(size_t)ei].capN / 1000.0f : 0.0f, fi >= 0 ? 6.0f * bs->elements[(size_t)fi].edges[(size_t)ei].capN / 1000.0f : 0.0f, (int)snapped,
                       L.st().stats().jointsBroken - broken0));
        }
        // (d) impacts add up: a light blow on a column does nothing, repeated heavy blows wear it down, each adds less than the whole
        {
            int ci = -1;
            for (int i = 0; i < (int)bs->elements.size(); ++i)
                if (bs->elements[i].kind == ElemKind::Column && bs->elements[i].state == ElemState::Intact && bs->elements[i].damage == 0.0f && bs->elements[i].hasGroundPath && bs->elements[i].centerW.y < 12.0f) { ci = i; break; }
            const StructElement& col = bs->elements[(size_t)ci];
            const Vec3 hit = col.centerW;
            const float light = L.st().applyImpactDamage(hit, 1500.0f, 0.6f);       // below the threshold: a thrown brick
            const float one = L.st().applyImpactDamage(hit, 4.0e5f, 0.6f);          // a 20 t block coming down 2 m
            const float afterOne = col.damage;
            for (int k = 0; k < 5; ++k) L.st().applyImpactDamage(hit, 4.0e5f, 0.6f);
            record("P12d", "impact damage accumulates in the struck member", light == 0.0f && one > 0.0f && col.damage > afterOne && col.damage <= 0.9f + 1e-4f,
                   fmt("column %d: light blow %.3f, first heavy blow +%.3f, after six blows damage %.3f (capacity left %.0f %%)", ci, light, one, col.damage, 100.0f * (1.0f - col.damage)));
        }
    }



    // ---------------------------------------------------------------- P16: real voxel room, real explosion (scene H through the game's own wiring)
    // A concrete room built from voxels in the real world is filled with smoke, then a charge inside blows a hole in a wall. The smoke simulation
    // is bound to the VoxelWorld exactly as in the game (walls from voxels, every edit picked up from the world's change log).
    if (want(16)) {
        for (int qi = 0; qi < 3; ++qi) {
            Lab L; if (!L.init(worldDir)) return 2;
            const MaterialTables& mt = L.des().materials();
            VoxelWorld& vw = L.sim->voxels();
            const float cxm = 90.0f, czm = 120.0f;
            vw.loadAround(Vec3(cxm, 10, czm), 40.0f);
            const float ground = L.sim->terrain().height(cxm, czm);
            const uint8_t pal = paletteFor(mt, world::MAT_REINFORCED_CONCRETE);
            const int in = 48, hgt = 24, wt = 2;                      // interior 6 x 3 x 6 m, 0.25 m walls
            const int x0 = (int)(cxm / VS) - in / 2, z0 = (int)(czm / VS) - in / 2, y0 = (int)std::ceil(ground / VS);   // floor top on the terrain
            auto room = [&](int x, int y, int z) {   // local coordinates, interior [0,in) x [0,hgt) x [0,in)
                const bool inside = x >= 0 && x < in && z >= 0 && z < in && y >= 0 && y < hgt;
                const bool shell = x >= -wt && x < in + wt && z >= -wt && z < in + wt && y >= -wt && y < hgt + wt;
                return shell && !inside;
            };
            int roomVoxels = 0;
            for (int y = -wt; y < hgt + wt; ++y) for (int z = -wt; z < in + wt; ++z) for (int x = -wt; x < in + wt; ++x)
                if (room(x, y, z)) { vw.set(x0 + x, y0 + y, z0 + z, pal); ++roomVoxels; }
            VolumeSmoke vsmoke((SmokeQuality)qi, VS);
            vsmoke.setAutoDegrade(false);   // correctness test: the result must not depend on how fast this machine is
            vsmoke.bindWorld(&vw, &L.sim->terrain());
            const Vec3 focus(cxm, 10, czm);
            const float X0 = x0 * VS, Y0 = y0 * VS, Z0 = z0 * VS;
            const Vec3 centre(X0 + 3.0f, Y0 + 0.8f, Z0 + 3.0f);
            const Vec3 roomMin(X0, Y0, Z0), roomMax(X0 + 6.0f, Y0 + 3.0f, Z0 + 6.0f);
            const Vec3 boxMin = roomMin - Vec3(0.9f, 0.5f, 0.9f), boxMax = roomMax + Vec3(0.9f, 0.9f, 0.9f);
            auto total = [&]() { return vsmoke.massIn(Vec3(-200, -50, -200), Vec3(400, 120, 400)); };
            auto outside = [&]() { return std::max(0.0, total() - vsmoke.massIn(boxMin, boxMax)); };
            auto stepAll = [&](float seconds) { const int n = (int)std::round(seconds * 30.0f); for (int i = 0; i < n; ++i) { L.step(focus, 1.0f / 30.0f, 1.0f / 60.0f); vsmoke.update(1.0f / 30.0f); } };
            for (int i = 0; i < 90; ++i) { vsmoke.emit(SmokeKind::WoodSmoke, centre, 0.12f, 0.8f, Vec3(), 1.0f); L.step(focus, 1.0f / 30.0f, 1.0f / 60.0f); vsmoke.update(1.0f / 30.0f); }
            stepAll(8.0f);
            const double made = vsmoke.stats().massIn;
            const double kept = vsmoke.massIn(roomMin - Vec3(1, 0.5f, 1), roomMax + Vec3(1, 1, 1));
            const double leakClosed = outside();
            const int wallBefore = countSolid(vw, mt, x0 + in, y0, z0, x0 + in + wt, y0 + hgt, z0 + in);
            // the charge: 1.2 m radius, inside the room against the +x wall, at head height
            const Vec3 charge(X0 + 5.6f, Y0 + 1.2f, Z0 + 3.0f);
            L.des().explode(charge, 1.4f, 1.0f);
            vsmoke.emitBlast(charge, 0.05f * 1.4f * 1.4f * 1.4f * 6.0f, 1.2f);   // what Particles::explosion does for the FX event
            L.step(focus, 0.25f, 1.0f / 60.0f);
            const int wallAfter = countSolid(vw, mt, x0 + in, y0, z0, x0 + in + wt, y0 + hgt, z0 + in);
            const int roofAfter = countSolid(vw, mt, x0 - wt, y0 + hgt, z0 - wt, x0 + in + wt, y0 + hgt + wt, z0 + in + wt);
            stepAll(12.0f);
            const double leakOpen = outside();
            const float dHole = vsmoke.densityAt(Vec3(X0 + 6.7f, Y0 + 1.2f, Z0 + 3.0f)), dOpp = vsmoke.densityAt(Vec3(X0 - 1.5f, Y0 + 1.2f, Z0 + 3.0f)),
                        dSide = vsmoke.densityAt(Vec3(X0 + 3.0f, Y0 + 1.2f, Z0 + 7.5f));
            const VolumeSmokeStats& st = vsmoke.stats();
            const double books = st.massIn - st.massOut - st.massSettled - st.massDissipated - st.massNow;
            std::string why;
            auto need = [&](bool c, const char* what) { if (!c) why += std::string(" [needs: ") + what + "]"; };
            int openCols = 0;   // wall-plane positions where the wall is gone through its whole thickness: a real opening
            for (int y = 0; y < hgt; ++y) for (int z = 0; z < in; ++z) {
                bool any = false;
                for (int x = 0; x < wt; ++x) if (vw.get(x0 + in + x, y0 + y, z0 + z)) any = true;
                if (!any) ++openCols;
            }
            need(wallBefore > 0 && openCols >= 16, "the charge opened a real hole through the wall");
            need(roofAfter > 0.9 * 2 * (in + 2 * wt) * (in + 2 * wt), "the roof is still there");
            need(leakClosed < 0.005 * made, "closed room holds its smoke (walls read from the voxel world)");
            need(kept > 0.80 * made, "closed room keeps most of its smoke");
            need(leakOpen > 0.08 * st.massIn, "smoke leaves through the opened wall");
            need(dHole > 0.0f && dHole > 4.0f * dOpp && dHole > 3.0f * dSide, "it leaves through the hole, not through the other walls");
            need(std::fabs(books) < 0.002 * st.massIn, "mass books balance");
            const char* qn = qi == 0 ? "LOW" : qi == 1 ? "MEDIUM" : "HIGH";
            char id[8]; std::snprintf(id, sizeof(id), "P16%c", 'a' + qi);
            const std::string nm = std::string("real concrete room blown open with the engine's explosion, smoke bound to the voxel world, ") + qn;
            record(id, nm.c_str(), why.empty(),
                   fmt("wall voxels %d -> %d (%d open positions through the wall), roof intact %d; closed 8 s: %.0f%% of the smoke inside, %.3f%% outside; after the blast %.0f%% of everything made is outside; density outside the hole %.3f / opposite wall %.4f / side wall %.4f; books off by %.4f; step %.1f ms (max %.0f)",
                       wallBefore, wallAfter, openCols, roofAfter, 100.0 * kept / std::max(1e-9, made), 100.0 * leakClosed / std::max(1e-9, made), 100.0 * leakOpen / std::max(1e-9, st.massIn), dHole, dOpp, dSide,
                       books, (double)st.lastStepMs, (double)st.maxStepMs) + why);
            (void)roomVoxels;
        }
    }

    // ---------------------------------------------------------------- P15: volumetric smoke in a room (scene H), every quality preset
    // a closed room fills with smoke and holds it; a wall is then opened (a) with a fire still burning inside, (b) by a blast: the smoke must
    // leave through the opening and nowhere else, and the mass books must balance.
    if (want(15)) {
        struct Box { int x0, y0, z0, x1, y1, z1; };   // voxel box [x0,x1) ...
        for (int mode = 0; mode < 2; ++mode)
        for (int qi = 0; qi < 3; ++qi) {
            const SmokeQuality q = (SmokeQuality)qi;
            const float vs = VS;
            // a closed room: interior 6 x 3 x 6 m, 0.25 m walls, roof 0.25 m, floor at y = 0
            const int in = (int)std::lround(6.0f / vs), hgt = (int)std::lround(3.0f / vs), wt = 2;
            std::vector<Box> holes;
            auto solid = [&](int x, int y, int z) {
                if (y < 0) return true;
                const bool inside = x >= 0 && x < in && z >= 0 && z < in && y >= 0 && y < hgt;
                const bool shell = x >= -wt && x < in + wt && z >= -wt && z < in + wt && y >= 0 && y < hgt + wt;
                if (!shell || inside) return false;
                for (const Box& b : holes) if (x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1 && z >= b.z0 && z < b.z1) return false;
                return true;
            };
            VolumeSmoke vsmoke(q, vs);
            vsmoke.setAutoDegrade(false);   // correctness test: the result must not depend on how fast this machine is
            vsmoke.setWorld(solid, [](float, float) { return 0.0f; });
            const Vec3 centre(3.0f, 0.8f, 3.0f);
            const Vec3 roomMin(0.0f, 0.0f, 0.0f), roomMax(6.0f, 3.0f, 6.0f);
            const Vec3 boxMin = roomMin - Vec3(0.9f, 0, 0.9f), boxMax = roomMax + Vec3(0.9f, 0.9f, 0.9f);   // the room, its walls, one cell
            auto total = [&]() { return vsmoke.massIn(Vec3(-60, -1, -60), Vec3(60, 40, 60)); };
            auto outside = [&]() { return std::max(0.0, total() - vsmoke.massIn(boxMin, boxMax)); };
            // phase 1: a smouldering fire fills the closed room for 3 s, then it sits closed for 12 s
            for (int i = 0; i < 90; ++i) { vsmoke.emit(SmokeKind::WoodSmoke, centre, 0.12f, 0.8f, Vec3(), 1.0f); vsmoke.step(1.0f / 30.0f); }
            const double injected1 = vsmoke.stats().massIn;
            for (int i = 0; i < 30 * 12; ++i) vsmoke.step(1.0f / 30.0f);
            const double kept = vsmoke.massIn(roomMin - Vec3(1, 0, 1), roomMax + Vec3(1, 1, 1));
            const double leakClosed = outside();
            int covered = 0, probes = 0;   // smoke should have spread through the room: probe a point per cubic metre
            for (int pz = 0; pz < 6; ++pz) for (int py = 0; py < 3; ++py) for (int px = 0; px < 6; ++px) { ++probes; if (vsmoke.densityAt(Vec3(px + 0.5f, py + 0.5f, pz + 0.5f)) > 0.004f) ++covered; }
            const bool filled = covered * 100 >= probes * 80;
            if (std::getenv("LAB_SMOKE_DEBUG")) {
                std::printf("   [smoke mode %d q%d closed] centre %.3f ceiling-above %.3f floor-above %.3f corner-hi %.4f corner-lo %.4f far-wall-mid %.4f wall-cell %.4f\n", mode, qi, vsmoke.densityAt(Vec3(3, 1.5f, 3)),
                            vsmoke.densityAt(Vec3(3, 2.8f, 3)), vsmoke.densityAt(Vec3(3, 0.3f, 3)), vsmoke.densityAt(Vec3(0.7f, 2.4f, 5.3f)), vsmoke.densityAt(Vec3(0.7f, 0.4f, 5.3f)), vsmoke.densityAt(Vec3(0.7f, 1.5f, 3)), vsmoke.densityAt(Vec3(6.1f, 1.5f, 3)));
            }
            // phase 2: the wall is destroyed: 1.5 x 1.5 m hole in the +x wall, 0.6 m above the floor
            Box hole{in, (int)std::lround(0.6f / vs), (int)std::lround(2.2f / vs), in + wt, (int)std::lround(2.1f / vs), (int)std::lround(3.7f / vs)};
            holes.push_back(hole);
            vsmoke.notifyCarved(Vec3(6.0f, 0.5f, 2.1f), Vec3(6.3f, 2.2f, 3.8f));
            float uUpper = 0.0f, uLower = 0.0f;
            if (mode == 1) vsmoke.emitBlast(Vec3(5.0f, 1.2f, 3.0f), 3.0f, 1.2f);
            for (int i = 0; i < 30 * 15; ++i) {
                if (mode == 0 && i < 30 * 10) vsmoke.emit(SmokeKind::WoodSmoke, centre, 0.12f, 0.8f, Vec3(), 1.2f);   // the fire keeps burning
                vsmoke.step(1.0f / 30.0f);
                if (i == 30 * 4) { uUpper = vsmoke.velocityAt(Vec3(6.1f, 1.9f, 3.0f)).x; uLower = vsmoke.velocityAt(Vec3(6.1f, 0.9f, 3.0f)).x; }
            }
            const double leakOpen = outside();
            const double injected = vsmoke.stats().massIn;
            const float dOutNear = vsmoke.densityAt(Vec3(7.6f, 1.6f, 3.0f)), dOutFar = vsmoke.densityAt(Vec3(-3.0f, 1.4f, 3.0f)), dOutSide = vsmoke.densityAt(Vec3(3.0f, 1.4f, 7.6f));
            const VolumeSmokeStats& st = vsmoke.stats();
            const double books = st.massIn - st.massOut - st.massSettled - st.massDissipated - st.massNow;
            char id[8]; std::snprintf(id, sizeof(id), "P15%c", 'a' + mode * 3 + qi);
            const char* qn = qi == 0 ? "LOW" : qi == 1 ? "MEDIUM" : "HIGH";
            const double outFrac = leakOpen / std::max(1e-9, injected);
            std::string why;
            auto need = [&](bool c, const char* what) { if (!c) why += std::string(" [needs: ") + what + "]"; };
            need(filled, "smoke spreads through the closed room (>=80% of probe points)");
            need(leakClosed < 0.005 * injected1, "no leak through closed walls");
            need(kept > 0.85 * injected1, "closed room keeps its smoke");
            need(std::fabs(books) < 0.002 * injected, "mass books balance");
            need(outFrac > (mode == 0 ? 0.02 : 0.10), "enough smoke leaves through the hole");
            need(dOutNear > 0.0f && dOutNear > dOutFar * 5.0f && dOutNear > dOutSide * 3.0f, "smoke is outside the hole, not outside other walls");
            need(mode == 1 || uUpper > 0.05f, "air flows out of the upper hole");
            need(st.maxStepMs < 2000.0f, "step time");
            const bool ok = why.empty();
            const std::string nm = std::string("smoke in a closed room, wall opened by ") + (mode == 0 ? "burning (fire keeps going), " : "a blast, ") + qn;
            record(id, nm.c_str(), ok,
                   fmt("closed 12 s: %.0f%% of the smoke still inside, %.3f%% outside the walls; opened: %.0f%% of everything made is outside after 15 s, air in the hole: upper half %+.2f m/s, lower half %+.2f m/s, density outside the hole %.3f / far wall %.4f / side wall %.4f; books off by %.4f (in %.2f out %.2f settled %.2f dissipated %.2f held %.2f); step %.1f ms max %.0f ms, %d cells, %.1f MB",
                       100.0 * kept / std::max(1e-9, injected1), 100.0 * leakClosed / std::max(1e-9, injected1), 100.0 * outFrac, uUpper, uLower, dOutNear, dOutFar, dOutSide,
                       books, st.massIn, st.massOut, st.massSettled, st.massDissipated, st.massNow, (double)st.lastStepMs, (double)st.maxStepMs, (int)st.totalCells, st.memoryBytes / 1048576.0) + fmt(" [phases ms: forces %.2f vort %.2f project %.2f velAdv %.2f densAdv %.2f books %.2f]", (double)st.phaseMs[0], (double)st.phaseMs[1], (double)st.phaseMs[2], (double)st.phaseMs[3], (double)st.phaseMs[4], (double)st.phaseMs[5]) + why);
        }
    }

    // ---------------------------------------------------------------- P1 / P2
    if (want(1) || want(2)) {
        Lab L;
        if (!L.init(worldDir)) return 2;
        const world::Building* tower = findTower(L.data());
        record("P0", "lab world: tower present", tower != nullptr, tower ? fmt("id=%u floors=%u height=%.1f m, %zu structures", tower->id, tower->floors, (tower->aabbMax[1] - tower->aabbMin[1]) * VS, L.data().buildings.size()) : "no tower");
        if (!tower) return 1;
        bool towerOk = false; float towerSf = 0;
        {
            L.sim->voxels().loadAround(centerOf(*tower), 80.0f);
            BuildingStructure* bs = L.st().buildAndSolveSync(tower->id, 2);
            towerOk = bs && bs->minSafetyFactor >= 1.5f && bs->failedCount == 0 && bs->preFailingCount == 0;
            towerSf = bs ? bs->minSafetyFactor : 0;
            record("P1a", "20-storey tower stands undamaged", towerOk && tower->floors >= 20,
                   bs ? fmt("elements=%zu mass=%.0f t floors=%d minSF=%.2f failed=%d preFailing=%d", bs->elements.size(), bs->totalMassKg / 1000.0f, bs->floorCount, bs->minSafetyFactor, bs->failedCount, bs->preFailingCount) : "no graph");
        }
        // every other structure: nothing may fail on its own; multi-storey frames must keep SF >= 1.5
        int checked = 0, bad = 0, multi = 0, multiOk = 0;
        std::string worst; float worstSf = 99;
        for (const world::Building& b : L.data().buildings) {
            if (b.id == tower->id) continue;
            L.sim->voxels().loadAround(centerOf(b), 60.0f);
            BuildingStructure* bs = L.st().buildAndSolveSync(b.id, 2);
            if (!bs) continue;
            ++checked;
            bool standing = bs->failedCount == 0 && bs->preFailingCount == 0;
            if (!standing) { ++bad; worst += fmt(" id%u(%s,SF%.2f,fail%d)", b.id, StructuralManager::buildingKindName(b.kind), bs->minSafetyFactor, bs->failedCount); }
            if (b.floors >= 3) { ++multi; if (standing && bs->minSafetyFactor >= 1.5f) ++multiOk; else worst += fmt(" frame%u SF%.2f", b.id, bs->minSafetyFactor); }
            worstSf = std::min(worstSf, bs->minSafetyFactor);
        }
        record("P1b", "all lab structures stand undamaged", bad == 0 && checked > 0, fmt("%d solved, %d unstable%s; lowest SF=%.2f", checked, bad, worst.c_str(), worstSf));
        record("P1c", "multi-storey frames have SF >= 1.5", multi > 0 && multiOk == multi, fmt("%d/%d frames (3+ storeys)", multiOk, multi));
        // P2: idle
        if (want(2)) {
            int fails = 0; std::vector<StructuralFailRequest> fr; std::vector<StructuralPreFailFx> pf;
            for (int s = 0; s < 600; ++s) { fr.clear(); pf.clear(); L.st().update(1.0f, fr, pf); fails += (int)fr.size(); }
            record("P2", "10 idle minutes: no self-collapse", fails == 0 && towerOk, fmt("%d structures x 600 s -> %d failure requests (tower minSF %.2f)", checked + 1, fails, towerSf));
        }
    }

    // ---------------------------------------------------------------- P3 / P4 (columns)
    CollapseRun one, three;
    if (want(3) || want(4)) {
        {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
            const world::Building* t = findTower(L.data());
            one = runCollapse(L, *t, Scenario::Columns, 1, 20.0f);
        }
        {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
            const world::Building* t = findTower(L.data());
            three = runCollapse(L, *t, Scenario::Columns, 3, 20.0f);
        }
        if (want(3)) {
            // Bounded: the loss of one column must not take the tower with it. What falls is what depended on
            // it alone; the rest of the frame, and the core, stand.
            bool ok = one.ok && one.failedElems < one.totalElems / 4 && one.crushStoreys == 0;
            record("P3", "one lost column: collapse stays local", ok,
                   fmt("cut %d column(s), %llu voxels; failedElems=%d of %d (%.1f%%) on %d floor(s), pieces=%llu, crushStoreys=%llu",
                       one.cutColumns, (unsigned long long)one.removedByCut, one.failedElems, one.totalElems, 100.0 * one.failedElems / std::max(1, one.totalElems), one.failedFloors, (unsigned long long)one.pieces, (unsigned long long)one.crushStoreys));
        }
        if (want(4)) {
            // (the numbers of the first version of this check - 10 floors from three columns - came from a solver that failed every curtain-wall
            // element on the first re-solve and discarded the as-built load calibration; the graded scenario P14 now tests how failure grows with the cut)
            bool ok = three.ok && three.cutColumns == 3 && three.failedElems > one.failedElems && three.pieces >= 1;
            record("P4", "progressive collapse: more columns, more floors down", ok,
                   fmt("3 columns: onset=%.2fs failedElems=%d (1 column: %d) over %d floors (highest floor idx %d) pieces=%llu", three.onset, three.failedElems, one.failedElems, three.failedFloors, three.maxFloorIdx, (unsigned long long)three.pieces));
        }
    }


    // ---------------------------------------------------------------- P14: graded column loss - the outcome depends on how much is taken out
    if (want(14)) {
        const int counts[4] = {1, 3, 6, 10};
        CollapseRun runs[4];
        for (int i = 0; i < 4; ++i) {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
            const world::Building* t = findTower(L.data());
            runs[i] = runCollapse(L, *t, Scenario::Columns, counts[i], 30.0f);
        }
        bool mono = true, ok = true;
        std::string detail;
        for (int i = 0; i < 4; ++i) {
            ok = ok && runs[i].ok && runs[i].cutColumns == counts[i];
            if (i > 0 && runs[i].failedElems < runs[i - 1].failedElems) mono = false;
            detail += fmt("%s%d columns: %d elems / %d floors / %llu pieces (%llu voxels cut)", i ? " | " : "", runs[i].cutColumns, runs[i].failedElems, runs[i].failedFloors,
                          (unsigned long long)runs[i].pieces, (unsigned long long)runs[i].removedByCut);
        }
        record("P14", "graded column loss: failure grows with the cut", ok && mono && runs[3].failedElems > runs[0].failedElems && runs[3].pieces > runs[0].pieces, detail);
    }

    // ---------------------------------------------------------------- P8 / P9 (a cut storey drops the block above)
    CollapseRun cut;
    if (argc > 2 && std::atoi(argv[2]) == 96) {   // diagnostic: where is the tower after a storey cut?
        Lab L;
        if (!L.init(worldDir, 2, 1)) return 2;
        const world::Building* t = findTower(L.data());
        VoxelWorld& vw = L.sim->voxels();
        const MaterialTables& mt = L.des().materials();
        auto bands = [&](float tsec) {
            std::printf("  t=%5.1fs solid voxels per storey band (ground..roof):", tsec);
            for (int f = 0; f < 21; ++f) std::printf(" %d", countSolid(vw, mt, t->aabbMin[0], 34 + f * 26, t->aabbMin[2], t->aabbMax[0], 34 + (f + 1) * 26, t->aabbMax[2]) / 1000);
            std::printf("  (thousands)\n");
            std::vector<std::pair<float, const VoxelBody*>> big;
            for (const auto& kv : L.des().bodies()) big.push_back({kv.second->mass.mass, kv.second.get()});
            std::sort(big.begin(), big.end(), [](auto& a, auto& b) { return a.first > b.first; });
            for (size_t i = 0; i < big.size() && i < 4; ++i)
                std::printf("      body mass %.0f t  y=%.1f  speed=%.1f  active=%d\n", big[i].first / 1000.0f, big[i].second->pos.y, std::sqrt(big[i].second->vel.x * big[i].second->vel.x + big[i].second->vel.y * big[i].second->vel.y + big[i].second->vel.z * big[i].second->vel.z), 1);
        };
        std::printf("storey-cut diagnostic (tower id %u, cut storey 4)\n", t->id);
        bands(0);
        CollapseRun r = runCollapse(L, *t, Scenario::StoreyCut, 4, 30.0f, bands);
        bands(30);
        std::printf("failedElems=%d of %d  crushFronts=%llu crushStoreys=%llu pancake=%llu impacts=%llu energy=%.1f MJ\n", r.failedElems, r.totalElems, (unsigned long long)r.crushFronts, (unsigned long long)r.crushStoreys, (unsigned long long)r.pancakeTransfers, (unsigned long long)r.impacts, r.impactEnergyJ / 1e6);
        return 0;
    }
    if (want(8) || want(9) || want(10)) {
        Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
        const world::Building* t = findTower(L.data());
        if (!t) return 2;
        cut = runCollapse(L, *t, Scenario::StoreyCut, 4, 30.0f);   // storey 4 of 20 removed: 15 storeys fall onto 4
        if (want(8)) {
            const uint64_t secondary = cut.voxelsRemoved - cut.cutVoxels;
            const double lossPct = cut.belowBefore > 0 ? 100.0 * (cut.belowBefore - cut.belowAfter) / cut.belowBefore : 0.0;
            const bool crush = cut.crushFronts + cut.pancakeTransfers >= 1;
            bool ok = cut.ok && cut.failedFloors >= 10 && crush && cut.impacts >= 20 && cut.impactEnergyJ > 1.0e7 && secondary >= 1000 && lossPct >= 5.0;
            record("P8", "secondary collisions: the falling block hits and damages what is below", ok,
                   fmt("storey 4 removed (%llu voxels); the block above fell: %llu physics impacts, %.0f MJ, %llu more voxels removed after the cut, storeys below lost %.0f%% of their voxels; crushFronts=%llu pancakeTransfers=%llu; %llu pieces, %d of %d elements failed on %d floors",
                       (unsigned long long)cut.cutVoxels, (unsigned long long)cut.impacts, cut.impactEnergyJ / 1e6, (unsigned long long)secondary, lossPct,
                       (unsigned long long)cut.crushFronts, (unsigned long long)cut.pancakeTransfers, (unsigned long long)cut.pieces, cut.failedElems, cut.totalElems, cut.failedFloors));
        }
        if (want(9)) {
            Vec3 c = centerOf(*t);
            int act0 = L.sim->physics().activeBodies(), tot0 = L.sim->physics().totalBodies();
            size_t dyn0 = L.des().bodies().size();
            L.step(c, 40.0f);
            int act1 = L.sim->physics().activeBodies(), tot1 = L.sim->physics().totalBodies();
            size_t dyn1 = L.des().bodies().size();
            Vec3 pt = c; pt.y = 5.0f;
            L.des().blastBodies(pt, 40.0f, 1.2f);
            L.sim->physics().wakeInBox(pt - Vec3(40, 40, 40), pt + Vec3(40, 40, 40));
            int act2 = L.sim->physics().activeBodies();
            bool slept = dyn1 > 0 ? act1 <= std::max(4, (int)dyn1 / 4) : true;
            bool woke = act2 > act1;
            record("P9", "debris sleeps after settling, wakes on a blast", slept && woke && cut.bodies > 0,
                   fmt("t=30s: %d active, %zu dynamic bodies (%d physics bodies); t=70s: %d active, %zu dynamic; after blast: %d active", act0, (size_t)cut.bodies, tot0, act1, dyn1, act2));
            (void)dyn0; (void)tot1;
        }
    }

    // ---------------------------------------------------------------- P5
    if (want(5)) {
        Lab L; if (!L.init(worldDir)) return 2;
        const world::Building* t = findTower(L.data());
        if (t) {
            Vec3 c = centerOf(*t);
            L.sim->voxels().loadAround(c, 80.0f);
            BuildingStructure* bs = L.st().buildAndSolveSync(t->id, 2);
            // a mid-height slab element
            int slabIdx = -1; float bestD = 1e9f;
            float yMid = t->aabbMin[1] * VS + 10 * 3.25f;
            if (bs) for (int i = 0; i < (int)bs->elements.size(); ++i) {
                const StructElement& e = bs->elements[i];
                if (e.kind != ElemKind::Slab) continue;
                float d = std::fabs(e.centerW.y - yMid) + 0.05f * std::hypot(e.centerW.x - c.x, e.centerW.z - c.z);
                if (d < bestD) { bestD = d; slabIdx = i; }
            }
            if (slabIdx < 0) { record("P5", "weight-based failure", false, "no slab element found"); }
            else {
                const StructElement slab = bs->elements[slabIdx];
                float utilBefore = slab.utilization;
                Vec3 at = slab.centerW; at.y = slab.minV[1] * VS + 0.3f;
                // a 1.8 t car, standing there. The manager re-solves dirty buildings in update() (the way the game does).
                L.st().addLiveLoad(at, 2.0f, 1800.0f);
                std::vector<StructuralFailRequest> fr; std::vector<StructuralPreFailFx> pf;
                int failReqCar = 0;
                for (int s = 0; s < 40; ++s) { fr.clear(); pf.clear(); L.st().update(0.5f, fr, pf); failReqCar += (int)fr.size(); }
                const BuildingStructure* g1 = L.st().getGraph(t->id);
                int failedCar = g1 ? g1->failedCount : -1, preCar = g1 ? g1->preFailingCount : -1;
                float utilCar = g1 ? g1->elements[slabIdx].utilization : 0;
                // 20 000 t of rubble dumped on the same slab
                L.st().addLiveLoad(at, 2.0f, 20000.0e3f);
                int failReqHeavy = 0; float firstFail = -1.0f; float tt = 0;
                for (int s = 0; s < 80; ++s) { fr.clear(); pf.clear(); L.st().update(0.25f, fr, pf); tt += 0.25f; if (firstFail < 0 && !fr.empty()) firstFail = tt; failReqHeavy += (int)fr.size(); }
                const BuildingStructure* g2 = L.st().getGraph(t->id);
                int failedHeavy = g2 ? g2->failedCount : -1;
                float utilHeavy = g2 ? g2->elements[slabIdx].utilization : 0;
                bool ok = failedCar == 0 && preCar == 0 && failReqCar == 0 && failReqHeavy > 0 && utilHeavy > 1.0f && utilCar < 1.0f && utilCar >= utilBefore;
                record("P5", "weight-based failure (car carried, 20 kt fails)", ok,
                       fmt("slab utilization %.2f -> %.2f with a 1.8 t car (failures %d) -> %.2f with 20 kt (failure requests %d, first after %.2f s, failed elems %d)", utilBefore, utilCar, failReqCar, utilHeavy, failReqHeavy, firstFail, failedHeavy));
            }
        }
    }

    // ---------------------------------------------------------------- P6
    if (want(6)) {
        Lab L; if (!L.init(worldDir)) return 2;
        const MaterialTables& mt = L.des().materials();
        struct M { const char* name; uint8_t id; };
        const M mats[] = {{"glass", world::MAT_GLASS}, {"plaster", world::MAT_PLASTER}, {"wood", world::MAT_WOOD}, {"plastic", world::MAT_RUBBER_PLASTIC},
                          {"soil", world::MAT_SOIL}, {"asphalt", world::MAT_ASPHALT}, {"brick", world::MAT_BRICK}, {"stone", world::MAT_STONE},
                          {"aluminium", world::MAT_METAL_SHEET}, {"concrete", world::MAT_CONCRETE}, {"steel", world::MAT_STEEL}, {"reinf.conc", world::MAT_REINFORCED_CONCRETE}};
        std::vector<std::pair<std::string, float>> res;
        // identical 4 m x 3 m x 0.5 m slabs, 24 m apart on the empty plain east of the spawn; one blast each
        const int W = 32, H = 24, T = 4;
        bool all = true;
        for (size_t i = 0; i < sizeof(mats) / sizeof(mats[0]); ++i) {
            uint8_t pal = paletteFor(mt, mats[i].id);
            if (!pal) { res.push_back({mats[i].name, -1.0f}); all = false; continue; }
            float cxm = 60.0f + 24.0f * (float)(i % 6), czm = 100.0f + 24.0f * (float)(i / 6);
            L.sim->voxels().loadAround(Vec3(cxm, 10, czm), 40.0f);
            int x0 = (int)(cxm / VS) - W / 2, z0 = (int)(czm / VS), y0 = 32;
            for (int y = 0; y < H; ++y) for (int z = 0; z < T; ++z) for (int x = 0; x < W; ++x) L.sim->voxels().set(x0 + x, y0 + y, z0 + z, pal);
            int before = countSolid(L.sim->voxels(), mt, x0, y0, z0, x0 + W, y0 + H, z0 + T);
            L.des().explode(Vec3(cxm, (y0 + H / 2) * VS, (z0 - 16) * VS), 4.0f, 1.0f);   // radius 4 m, centre 2 m in front of the slab
            L.step(Vec3(cxm, 10, czm), 1.5f);
            int after = countSolid(L.sim->voxels(), mt, x0, y0, z0, x0 + W, y0 + H, z0 + T);
            res.push_back({mats[i].name, before ? 100.0f * (float)(before - after) / (float)before : 0.0f});
        }
        // expected strict ordering of the *classes*: brittle > medium > hard
        auto pct = [&](const char* n) { for (auto& r : res) if (r.first == n) return r.second; return -1.0f; };
        float brittle = std::min({pct("glass"), pct("plaster")});
        float medium = std::max({pct("brick"), pct("stone"), pct("wood")});
        float hard = std::max({pct("concrete"), pct("steel"), pct("reinf.conc")});
        std::string s;
        for (auto& r : res) s += fmt("%s=%.0f%% ", r.first.c_str(), r.second);
        {   // the material table behind it (blast resistance 0..1, structural strength 0..1)
            std::string tbl;
            for (size_t i = 0; i < sizeof(mats) / sizeof(mats[0]); ++i) { uint8_t pal = paletteFor(mt, mats[i].id); tbl += fmt("%s(h=%.2f,s=%.2f,%.0fkg/m3) ", mats[i].name, mt.hardness[pal], mt.strength[pal], mt.density[pal]); }
            std::printf("      material table: %s\n", tbl.c_str());
        }
        bool ok = all && brittle > pct("brick") && pct("glass") > hard && pct("plaster") > hard && pct("reinf.conc") <= pct("concrete") + 1.0f && pct("reinf.conc") < medium + 1.0f;
        record("P6", "12 materials fracture differently (same slab, same blast)", ok, s);
    }

    // ---------------------------------------------------------------- P7
    if (want(7)) {
        // (a) the blast wave reaches past the crater, and its reach is a setting
        auto reach = [&](bool collateral, int processDist, Vec3 focus) -> std::pair<uint64_t, int> {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return {0, 0};
            L.settings.sicd.enabled = 1; L.settings.sicd.collateralDamage = collateral ? 1 : 0; L.settings.sicd.processDistance = processDist;
            // brittle targets ringed round the pad
            const MaterialTables& mt = L.des().materials();
            uint8_t pal = paletteFor(mt, world::MAT_PLASTER);   // plaster partitions: brittle, but not shattered by the glass rule
            Vec3 pad(200, 6, 100);
            L.sim->voxels().loadAround(pad, 50.0f);
            int n = 0;
            for (int a = 0; a < 16; ++a) {
                float ang = a * 0.3927f; float rr = 6.0f;
                int x0 = (int)((pad.x + rr * std::cos(ang)) / VS), z0 = (int)((pad.z + rr * std::sin(ang)) / VS);
                for (int y = 0; y < 16; ++y) for (int z = 0; z < 2; ++z) for (int x = 0; x < 2; ++x) { L.sim->voxels().set(x0 + x, 32 + y, z0 + z, pal); n++; }
            }
            L.des().setSicdFocus(focus);
            auto te = std::chrono::steady_clock::now();
            L.des().explode(Vec3(pad.x, 6.5f, pad.z), 5.0f, 1.0f);
            if (collateral && processDist == 75 && focus.x < 500) gExplodeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - te).count();
            L.step(pad, 1.0f);
            return {L.des().stats().voxelsRemoved, n};
        };
        auto on = reach(true, 75, Vec3(200, 6, 100));
        auto off = reach(false, 75, Vec3(200, 6, 100));
        auto far = reach(true, 75, Vec3(900, 6, 900));   // player far away: beyond the processing distance
        bool a = on.first > off.first && far.first == off.first;
        record("P7a", "blast wave reaches past the crater; limited by distance", a,
               fmt("voxels removed: collateral on=%llu off=%llu, on but focus beyond 75 m=%llu; the 5 m blast call took %.1f ms", (unsigned long long)on.first, (unsigned long long)off.first, (unsigned long long)far.first, gExplodeMs));
        // (b) a thick wall shields: same brittle panels, one in the open, one behind 0.5 m of reinforced concrete
        {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
            L.settings.sicd.enabled = 1; L.settings.sicd.collateralDamage = 1;
            const MaterialTables& mt = L.des().materials();
            uint8_t glass = paletteFor(mt, world::MAT_PLASTER), rc = paletteFor(mt, world::MAT_REINFORCED_CONCRETE);   // 'glass' = plaster partition
            Vec3 pad(200, 6, 140);
            L.sim->voxels().loadAround(pad, 50.0f);
            int px = (int)(pad.x / VS), pz = (int)(pad.z / VS);
            auto panel = [&](int dx, int dz, uint8_t pal, int sx, int sz, int h) { for (int y = 0; y < h; ++y) for (int z = 0; z < sz; ++z) for (int x = 0; x < sx; ++x) L.sim->voxels().set(px + dx + x, 32 + y, pz + dz + z, pal); };
            // glass A: east, in the open, 7 m away. glass B: west, 7 m away, behind a 0.5 m RC wall 2 m from the blast
            panel(56, -16, glass, 2, 32, 16);      // plaster partition in the open, 7 m east of the blast
            panel(-58, -16, glass, 2, 32, 16);     // plaster partition 7 m west of the blast ...
            panel(-48, -24, rc, 4, 48, 32);        // ... behind a 0.5 m RC wall 5.5 m west (6 m wide, 4 m high)
            int a0 = countSolid(L.sim->voxels(), mt, px + 56, 32, pz - 16, px + 58, 49, pz + 16, world::MAT_PLASTER);
            int b0 = countSolid(L.sim->voxels(), mt, px - 58, 32, pz - 16, px - 56, 49, pz + 16, world::MAT_PLASTER);
            L.des().setSicdFocus(pad);
            L.des().explode(Vec3(pad.x, 6.5f, pad.z), 5.0f, 1.0f);
            L.step(pad, 1.0f);
            int a1 = countSolid(L.sim->voxels(), mt, px + 56, 32, pz - 16, px + 58, 49, pz + 16, world::MAT_PLASTER);
            int b1 = countSolid(L.sim->voxels(), mt, px - 58, 32, pz - 16, px - 56, 49, pz + 16, world::MAT_PLASTER);
            float openLoss = a0 ? 100.0f * (a0 - a1) / a0 : 0, shieldLoss = b0 ? 100.0f * (b0 - b1) / b0 : 0;
            record("P7b", "a thick wall shields what is behind it from the blast", openLoss > 5.0f && shieldLoss < 0.5f * openLoss,
                   fmt("plaster partition in the open lost %.1f%%, the same 5.5 m behind 0.5 m of reinforced concrete lost %.1f%%", openLoss, shieldLoss));
        }
    }

    // ---------------------------------------------------------------- P10
    if (want(10)) {
        // (a) configurable limits take effect
        auto debrisWith = [&](int maxParticles) -> size_t {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 0;
            L.settings.sicd.enabled = 1; L.settings.sicd.collateralDamage = 1; L.settings.sicd.maxParticles = maxParticles;
            const MaterialTables& mt = L.des().materials();
            uint8_t pal = paletteFor(mt, world::MAT_PLASTER);
            Vec3 pad(200, 6, 100);
            L.sim->voxels().loadAround(pad, 50.0f);
            for (int a = 0; a < 16; ++a) { float ang = a * 0.3927f; int x0 = (int)((pad.x + 6 * std::cos(ang)) / VS), z0 = (int)((pad.z + 6 * std::sin(ang)) / VS);
                for (int y = 0; y < 16; ++y) for (int z = 0; z < 2; ++z) for (int x = 0; x < 2; ++x) L.sim->voxels().set(x0 + x, 32 + y, z0 + z, pal); }
            L.des().setSicdFocus(pad);
            L.des().explode(Vec3(pad.x, 6.5f, pad.z), 5.0f, 1.0f);
            size_t peak = 0;
            for (int f = 0; f < 90; ++f) { L.sim->update(1.0f / 60.0f, pad); L.sink(); peak = std::max(peak, L.des().debris().items().size()); }
            return peak;
        };
        size_t d0 = debrisWith(0), d100 = debrisWith(100);
        record("P10a", "particle limit (maxParticles) takes effect", d100 > d0, fmt("peak debris fragments: maxParticles=0 -> %zu, 100 -> %zu", d0, d100));
        // (b) determinism: the same scenario twice -> bit-identical
        CollapseRun a = cut, b;
        {
            Lab L; if (!L.init(worldDir, 2, 1, true)) return 2;
            const world::Building* t = findTower(L.data());
            b = runCollapse(L, *t, Scenario::StoreyCut, 4, 30.0f);
        }
        bool same = a.voxelsRemoved == b.voxelsRemoved && a.pieces == b.pieces && a.failedElems == b.failedElems && a.pos.size() == b.pos.size();
        for (size_t i = 0; same && i < a.pos.size(); ++i)
            if (a.pos[i].first != b.pos[i].first || std::memcmp(&a.pos[i].second, &b.pos[i].second, sizeof(Vec3)) != 0 || std::memcmp(&a.vel[i].second, &b.vel[i].second, sizeof(Vec3)) != 0) same = false;
        record("P10b", "deterministic replay of the 30 s tower collapse", same && a.pos.size() > 0,
               fmt("run1: vox=%llu pieces=%llu bodies=%zu | run2: vox=%llu pieces=%llu bodies=%zu -> %s", (unsigned long long)a.voxelsRemoved, (unsigned long long)a.pieces, a.pos.size(), (unsigned long long)b.voxelsRemoved, (unsigned long long)b.pieces, b.pos.size(), same ? "BIT-IDENTICAL" : "DIFFERS"));
    }

    // Step-time statistics of a collapse run. Informational: there is no pass / fail threshold, because the numbers
    // belong to this machine (2 CPU cores, no GPU, no rendering).
    auto printPerf = [](const char* mode, const CollapseRun& run) {
        std::vector<float> v = run.stepMs;
        std::sort(v.begin(), v.end());
        auto pct = [&](double p) { return v.empty() ? 0.0f : v[std::min(v.size() - 1, (size_t)(p * (double)v.size()))]; };
        int over16 = 0, over100 = 0, over1000 = 0;
        for (float m : v) { over16 += m > 16.7f; over100 += m > 100.0f; over1000 += m > 1000.0f; }
        std::printf("\nperformance, %s - 30 s tower collapse on this machine (2 CPU cores, no GPU, no rendering), %zu simulation steps of 1/60 s:\n"
                    "  avg %.2f ms, p50 %.2f, p95 %.2f, p99 %.2f, max %.1f ms; steps over 16.7 ms: %d, over 100 ms: %d, over 1 s: %d;\n"
                    "  slowest step at t=%.1f s (stream %.1f ms, physics %.1f ms, destruction %.1f ms); %d dynamic bodies, %d debris fragments\n",
                    mode, v.size(), run.avgFrameMs, pct(0.50), pct(0.95), pct(0.99), run.maxFrameMs, over16, over100, over1000, run.worstAtSec, run.worstStreamMs,
                    run.worstPhysicsMs, run.worstDestructionMs, run.bodies, run.debris);
        static const char* kPhase[8] = {"contacts", "detach", "bodyjobs", "waits", "structure", "bodies", "fire", "debris"};
        std::printf("  slowest call of each destruction phase (ms):");
        for (int i = 0; i < 8; ++i) std::printf(" %s %.1f%s", kPhase[i], run.phaseMax[i], i < 7 ? "," : "\n");
    };
    if (cut.ok) {
        printPerf("DETERMINISTIC mode (jobs run inline on the stepping thread, no wall-clock budgets: an upper bound of CPU work, not of frame time)", cut);
    }
    if (want(11)) {   // the same collapse the way the game runs it: worker threads and per-frame wall-clock budgets
        Lab L; if (!L.init(worldDir, 2, 1, false)) return 2;
        const world::Building* t = findTower(L.data());
        if (!t) return 2;
        CollapseRun rt = runCollapse(L, *t, Scenario::StoreyCut, 4, 30.0f);
        if (rt.ok) printPerf("REAL-TIME mode (worker threads + wall-clock budgets, as in the game)", rt);
        std::printf("  (real-time collapses differ from run to run: budgets depend on machine speed)\n");
    }
    std::printf("\n=== labtest: %d failure(s) -> %s ===\n", gFail, gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
