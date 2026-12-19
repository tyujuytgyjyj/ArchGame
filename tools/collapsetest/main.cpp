// Phase 11 structural collapse test: overturning moment, lean and topple, progressive pancaking with
// momentum transfer, creaks and groans before failure, energy-scaled dust and rumble, no floating
// islands or jittering rubble once it has all come down.
//   collapsetest <worldDir>          (CT_ONLY=ABCDE runs a subset, CT_VERBOSE=1 prints timelines)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "core/Log.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "destruction/StructuralGraph.h"
#include "fx/CollapseFx.h"
#include "game/Simulation.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

using namespace ag;

static int fails = 0;
static bool verbose = false;
static void check(bool ok, const char* what, double v, const char* unit, double lo, double hi) {
    std::printf("    %-62s %10.3f %-6s (ok %.3g..%.3g) %s\n", what, v, unit, lo, hi, ok ? "ok" : "FAIL");
    std::fflush(stdout);
    if (!ok) ++fails;
}
static void range(const char* what, double v, const char* unit, double lo, double hi) { check(v >= lo && v <= hi, what, v, unit, lo, hi); }

static const world::Building* findKind(const world::World& w, uint8_t kind, int minH, int skip) {
    int seen = 0;
    for (const world::Building& b : w.buildings) {
        if (b.kind != kind || b.aabbMax[1] - b.aabbMin[1] < minH) continue;
        if (seen++ == skip) return &b;
    }
    return nullptr;
}
static Vec3 centre(const world::Building& b) {
    return Vec3(0.5f * (b.aabbMin[0] + b.aabbMax[0]) * VS, 0.5f * (b.aabbMin[1] + b.aabbMax[1]) * VS, 0.5f * (b.aabbMin[2] + b.aabbMax[2]) * VS);
}
static float tiltDeg(const Quat& q) { return std::acos(std::clamp(q.rotate(Vec3(0, 1, 0)).y, -1.0f, 1.0f)) * 57.2958f; }

struct Run {
    Settings st;
    std::unique_ptr<Simulation> sim;
    const world::Building* b = nullptr;
    bool init(const std::string& dir, Preset p, int structQ, int kindSkip) {
        st = Settings();
        st.applyPreset(p);
        st.video.renderDistance = 96;
        if (structQ >= 0) st.gameplay.structuralRealism = structQ;
        sim = std::make_unique<Simulation>(st);
        std::string err;
        if (!sim->init(dir, err)) { std::fprintf(stderr, "world: %s\n", err.c_str()); return false; }
        b = findKind(sim->data(), 0, 80, kindSkip);
        if (!b) { std::fprintf(stderr, "no tower #%d\n", kindSkip); return false; }
        sim->voxels().loadAround(centre(*b), 80.0f);
        sim->destruction().structural().buildAndSolveSync(b->id, std::max(1, st.gameplay.structuralRealism));
        return true;
    }
};

// What happened, frame by frame.
struct Watch {
    float t = 0;
    float firstGroan = -1, firstCreak = -1, firstBigPiece = -1;
    int creaks = 0, groans = 0;
    float maxCreakRate = 0;            // creak + groan events in any 1 s window
    std::vector<float> creakTimes;
    float bigMass = 0;                 // the largest piece seen (the block)
    uint32_t bigId = 0;
    float bigMaxTilt = 0;              // world tilt of it, or of its largest descendant
    Vec3 bigCom0, bigComLast;
    bool bigSeen = false;
    float maxSpeed = 0;
    float collapseEnergyPerKgM = -1;   // e / (m g) of the block's Collapse FX = drop height it expects
    float maxRumble = 0;               // rumble at 60 m from the largest collapse
    float maxDust = 0;
};

static void step(Run& r, Watch& w, float seconds) {
    Destruction& D = r.sim->destruction();
    Vec3 c = centre(*r.b);
    for (int i = 0; i < (int)std::lround(seconds * 60); ++i) {
        auto t0 = std::chrono::steady_clock::now();
        r.sim->update(1.0f / 60.0f, c);
        // real-time pacing: background jobs (building the pieces) get the wall time a frame gives them
        std::this_thread::sleep_until(t0 + std::chrono::microseconds(16667));
        w.t += 1.0f / 60.0f;
        for (const FxEvent& e : D.fx()) {
            if (e.type == FxType::Creak || e.type == FxType::Groan) {
                w.creakTimes.push_back(w.t);
                (e.type == FxType::Creak ? w.creaks : w.groans)++;
                if (e.type == FxType::Groan && w.firstGroan < 0) w.firstGroan = w.t;
                if (e.type == FxType::Creak && w.firstCreak < 0) w.firstCreak = w.t;
            }
            if (e.type == FxType::Collapse && e.mass > 1.0e6f) {
                if (w.firstBigPiece < 0) w.firstBigPiece = w.t;
                if (e.mass >= w.bigMass) w.collapseEnergyPerKgM = e.energy / (e.mass * 9.81f);
                w.maxRumble = std::max(w.maxRumble, collapsefx::rumble(e.energy, 60.0f));
                w.maxDust = std::max(w.maxDust, collapsefx::dustSize(e.energy));
            }
        }
        D.fx().clear();
        // creak rate over the last second
        while (!w.creakTimes.empty() && w.creakTimes.front() < w.t - 1.0f) w.creakTimes.erase(w.creakTimes.begin());
        w.maxCreakRate = std::max(w.maxCreakRate, (float)w.creakTimes.size());
        const VoxelBody* big = nullptr;
        for (const auto& kv : D.bodies()) {
            const VoxelBody& vb = *kv.second;
            if (!big || vb.mass.mass > big->mass.mass) big = &vb;
            if (length(vb.vel) > w.maxSpeed) {
                w.maxSpeed = length(vb.vel);
                if (verbose && w.maxSpeed > 40.0f) {
                    Vec3 p = vb.toWorld(vb.mass.com);
                    std::printf("      fast: body %u %.2f t %u vox tag %d age %.2f at (%.1f %.1f %.1f) v (%.1f %.1f %.1f)\n", vb.id, vb.mass.mass / 1000,
                                vb.mass.voxels, vb.tag, vb.age, p.x, p.y, p.z, vb.vel.x, vb.vel.y, vb.vel.z);
                }
            }
        }
        if (big && big->mass.mass > 1.0e6f) {
            if (!w.bigSeen) { w.bigSeen = true; w.bigCom0 = big->toWorld(big->mass.com); }
            if (big->mass.mass > w.bigMass * 0.5f || big->id == w.bigId) {
                w.bigMaxTilt = std::max(w.bigMaxTilt, tiltDeg(big->rot));
                w.bigComLast = big->toWorld(big->mass.com);
            }
            if (big->mass.mass > w.bigMass) { w.bigMass = big->mass.mass; w.bigId = big->id; }
        }
        if (verbose && i % 30 == 29) {
            const BuildingStructure* bs = D.structural().getGraph(r.b->id);
            const StructuralStats& ss = D.structural().stats();
            std::printf("    t=%5.1f bodies %3zu big %7.0f t tilt %5.1f%s v %5.1f | pancake %d/%d topple %d drop %d sf %.2f pre %d failed %d | creak %d groan %d\n",
                        w.t, D.bodies().size(), big ? big->mass.mass / 1000 : 0, big ? tiltDeg(big->rot) : 0, big && big->hinge ? "H" : " ",
                        big ? length(big->vel) : 0, ss.pancakeBreaks, ss.slabImpactChecks, ss.toppleEvents, ss.dropEvents,
                        bs ? bs->minSafetyFactor : -1.0f, bs ? bs->preFailingCount : -1, bs ? bs->failedCount : -1, w.creaks, w.groans);
            std::fflush(stdout);
        }
    }
}

// Voxels left hanging in the air: 6-connected components of solid voxels in the box that reach
// neither the ground (foundation, or the terrain surface) nor the edge of the box.
struct Islands { int islands = 0, voxels = 0, largest = 0; };
static Islands floatingIslands(Run& r, const int mn[3], const int mx[3]) {
    VoxelWorld& vw = r.sim->voxels();
    const world::World& wd = r.sim->data();
    const int sx = mx[0] - mn[0] + 1, sy = mx[1] - mn[1] + 1, sz = mx[2] - mn[2] + 1;
    std::vector<int8_t> st((size_t)sx * sy * sz, 0);   // 0 unvisited, 1 visited
    auto idx = [&](int x, int y, int z) { return ((size_t)(y - mn[1]) * sz + (z - mn[2])) * sx + (x - mn[0]); };
    Islands out;
    std::vector<int> q;
    for (int y = mn[1]; y <= mx[1]; ++y)
        for (int z = mn[2]; z <= mx[2]; ++z)
            for (int x = mn[0]; x <= mx[0]; ++x) {
                if (st[idx(x, y, z)] || !vw.get(x, y, z)) continue;
                q.clear();
                q.push_back((int)idx(x, y, z));
                st[idx(x, y, z)] = 1;
                bool anchored = false;
                for (size_t qi = 0; qi < q.size(); ++qi) {
                    int id = q[qi];
                    int cx = mn[0] + id % sx, cz = mn[2] + (id / sx) % sz, cy = mn[1] + id / (sx * sz);
                    uint8_t v = vw.get(cx, cy, cz);
                    if (wd.palette[v].material == world::MAT_FOUNDATION) anchored = true;
                    if (cy * VS <= r.sim->terrain().height((cx + 0.5f) * VS, (cz + 0.5f) * VS) + 0.3f) anchored = true;
                    if (cx == mn[0] || cx == mx[0] || cz == mn[2] || cz == mx[2] || cy == mn[1] || cy == mx[1]) anchored = true;
                    static const int d[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                    for (const auto& o : d) {
                        int nx = cx + o[0], ny = cy + o[1], nz = cz + o[2];
                        if (nx < mn[0] || nx > mx[0] || ny < mn[1] || ny > mx[1] || nz < mn[2] || nz > mx[2]) continue;
                        size_t ni = idx(nx, ny, nz);
                        if (st[ni] || !vw.get(nx, ny, nz)) continue;
                        st[ni] = 1;
                        q.push_back((int)ni);
                    }
                }
                if (!anchored) {
                    if (verbose && out.islands < 12) {
                        int id = q[0];
                        int cx = mn[0] + id % sx, cz = mn[2] + (id / sx) % sz, cy = mn[1] + id / (sx * sz);
                        uint8_t v = vw.get(cx, cy, cz);
                        std::printf("      island %zu voxels at (%.1f %.1f %.1f) material %d, ground %.1f\n", q.size(), cx * VS, cy * VS, cz * VS,
                                    wd.palette[v].material, r.sim->terrain().height(cx * VS, cz * VS));
                    }
                    ++out.islands;
                    out.voxels += (int)q.size();
                    out.largest = std::max(out.largest, (int)q.size());
                }
            }
    return out;
}

// Wait until the collapse is over (no voxel broken and no piece made for 3 s), at most maxS seconds.
static float untilQuiet(Run& r, Watch& w, float maxS) {
    Destruction& D = r.sim->destruction();
    uint64_t rem = D.stats().voxelsRemoved, pcs = D.stats().piecesSpawned;
    float quiet = 0.0f, t = 0.0f;
    while (t < maxS && (quiet < 3.0f || D.sweepsPending() > 0 || !D.idle())) {
        step(r, w, 0.5f);
        t += 0.5f;
        bool same = D.stats().voxelsRemoved == rem && D.stats().piecesSpawned == pcs;
        quiet = same ? quiet + 0.5f : 0.0f;
        rem = D.stats().voxelsRemoved;
        pcs = D.stats().piecesSpawned;
    }
    return t;
}

// Rubble at rest: over a few seconds, bodies that are awake and moving but going nowhere (jitter).
struct Rest { int jitter = 0, awake = 0, bodies = 0; float maxRestSpeed = 0; };
static Rest restCheck(Run& r, float seconds) {
    Destruction& D = r.sim->destruction();
    struct Track { Vec3 p0, last; float path = 0; int awakeFrames = 0; };
    std::unordered_map<uint32_t, Track> tr;
    Vec3 c = centre(*r.b);
    int frames = (int)std::lround(seconds * 60);
    for (int i = 0; i < frames; ++i) {
        r.sim->update(1.0f / 60.0f, c);
        D.fx().clear();
        for (const auto& kv : D.bodies()) {
            const VoxelBody& vb = *kv.second;
            Vec3 p = vb.toWorld(vb.mass.com);
            auto it = tr.find(vb.id);
            if (it == tr.end()) { tr[vb.id] = {p, p, 0.0f, 0}; continue; }
            it->second.path += length(p - it->second.last);
            it->second.last = p;
            if (vb.active) it->second.awakeFrames++;
        }
    }
    Rest out;
    for (const auto& kv : D.bodies()) {
        const VoxelBody& vb = *kv.second;
        auto it = tr.find(vb.id);
        if (it == tr.end()) continue;
        ++out.bodies;
        const Track& t = it->second;
        float net = length(t.last - t.p0);
        if (vb.active) ++out.awake;
        // jitter: still awake at the end, having moved about all window and got nowhere
        if (vb.active && t.awakeFrames > frames * 3 / 4 && t.path > 0.25f && net < 0.35f * t.path) {
            ++out.jitter;
            if (verbose) {
                Vec3 p = vb.toWorld(vb.mass.com);
                float ground = r.sim->terrain().height(p.x, p.z);
                int overlap = 0, solid = 0;
                for (int y = 0; y < vb.grid.sy; ++y)
                    for (int z = 0; z < vb.grid.sz; ++z)
                        for (int x = 0; x < vb.grid.sx; ++x) {
                            if (!vb.grid.at(x, y, z)) continue;
                            ++solid;
                            Vec3 wp = vb.toWorld(Vec3(x + 0.5f, y + 0.5f, z + 0.5f) * vb.grid.vs);
                            if (r.sim->voxels().get((int)std::floor(wp.x / VS), (int)std::floor(wp.y / VS), (int)std::floor(wp.z / VS))) ++overlap;
                        }
                std::printf("      jitter: body %u %.1f t %u vox tag %d at (%.1f %.1f %.1f) ground %.1f v (%.2f %.2f %.2f) path %.2f net %.2f age %.1f inside-static %d/%d slow %.2f calm %.2f jam %d wait? %d\n", vb.id,
                            vb.mass.mass / 1000, vb.mass.voxels, vb.tag, p.x, p.y, p.z, ground, vb.vel.x, vb.vel.y, vb.vel.z, t.path, net, vb.age, overlap, solid, vb.slowTime, vb.calmTime, (int)vb.jammed, (int)vb.rebuildPending);
            }
        }
        if (t.awakeFrames > frames * 3 / 4) out.maxRestSpeed = std::max(out.maxRestSpeed, length(vb.vel));
    }
    return out;
}

static void carveBox(Run& r, int x0, int x1, float y0, float y1) {
    const world::Building& b = *r.b;
    for (int z = b.aabbMin[2]; z < b.aabbMax[2]; z += 5)
        for (int x = x0; x < x1; x += 5)
            for (float y = y0; y <= y1; y += 1.4f) r.sim->destruction().carve(Vec3(x * VS, y, z * VS), 1.8f, 2.5f, false);
}

// Mean utilisation of the standing supports of one storey near the cut edge and near the far edge.
static void edgeLoads(const BuildingStructure& bs, float yLo, float yHi, float xNearLo, float xNearHi, float xFarLo, float xFarHi,
                      double& near, double& far) {
    double sn = 0, sf = 0;
    int nn = 0, nf = 0;
    for (const StructElement& el : bs.elements) {
        if ((el.kind != ElemKind::Column && el.kind != ElemKind::Wall) || el.state == ElemState::Failed || !el.hasGroundPath) continue;
        if (el.centerW.y < yLo || el.centerW.y > yHi) continue;
        if (el.centerW.x >= xNearLo && el.centerW.x <= xNearHi) { sn += el.utilization; ++nn; }
        if (el.centerW.x >= xFarLo && el.centerW.x <= xFarHi) { sf += el.utilization; ++nf; }
    }
    near = nn ? sn / nn : 0;
    far = nf ? sf / nf : 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: collapsetest <worldDir>\n"); return 2; }
    std::string dir = argv[1];
    verbose = std::getenv("CT_VERBOSE") != nullptr;
    const char* only = std::getenv("CT_ONLY");
    auto want = [&](char c) { return !only || std::strchr(only, c) != nullptr; };

    if (want('A')) {
        std::printf("\n[A] collapse FX: dust and camera rumble from the energy released\n");
        const float small = 5000.0f * 9.81f * 5.0f, big = 14.0e6f * 9.81f * 40.0f;   // 5 t from 5 m, 14,000 t from 40 m
        range("dust size, 5 t piece falling 5 m", collapsefx::dustSize(small), "", 4, 12);
        range("dust size, 14,000 t block falling 40 m", collapsefx::dustSize(big), "", 100, 140);
        range("dust particles, block / piece", (double)collapsefx::dustParticles(big) / collapsefx::dustParticles(small), "x", 5, 30);
        range("rumble, block at 30 m", collapsefx::rumble(big, 30), "", 0.35, 0.8);
        range("rumble, block at 500 m", collapsefx::rumble(big, 500), "", 0.0, 0.08);
        range("rumble, 5 t piece at 20 m", collapsefx::rumble(small, 20), "", 0.0, 0.08);
        bool mono = true;
        for (float e = 1e4f; e < 1e10f; e *= 3.0f)
            for (float d = 5; d < 800; d *= 1.5f)
                mono = mono && collapsefx::rumble(e * 3, d) >= collapsefx::rumble(e, d) && collapsefx::rumble(e, d * 1.5f) <= collapsefx::rumble(e, d) &&
                       collapsefx::dustSize(e * 3) >= collapsefx::dustSize(e);
        check(mono, "rumble grows with energy, fades with distance; dust grows", mono, "", 1, 1);
        range("rumble lasts longer for the heavier mass (s)", collapsefx::rumbleSeconds(14.0e6f) - collapsefx::rumbleSeconds(5000.0f), "s", 1.0, 3.0);
    }

    if (want('B')) {
        std::printf("\n[B] overturning moment: a one-sided cut loads the supports on that side (tower, Medium)\n");
        Run r;
        if (!r.init(dir, Preset::Medium, 2, 2)) return 2;
        const world::Building& b = *r.b;
        const float xMin = b.aabbMin[0] * VS, xMax = b.aabbMax[0] * VS, span = xMax - xMin;
        const float cutX = xMin + span * 0.62f;
        const float yLo = (b.aabbMin[1] + 2) * VS, yHi = yLo + 8.0f;
        double n0, f0, n1, f1;
        const BuildingStructure* bs = r.sim->destruction().structural().getGraph(b.id);
        edgeLoads(*bs, yLo, yHi + 6, cutX - 6.5f, cutX - 2.0f, xMin, xMin + 4.5f, n0, f0);
        float sf0 = bs->minSafetyFactor;
        carveBox(r, (int)std::floor(cutX / VS), b.aabbMax[0], yLo, yHi);
        Watch w;
        step(r, w, 4.0f);
        bs = r.sim->destruction().structural().getGraph(b.id);
        edgeLoads(*bs, yLo, yHi + 6, cutX - 6.5f, cutX - 2.0f, xMin, xMin + 4.5f, n1, f1);
        std::printf("    intact: near/far utilisation %.3f / %.3f (sf %.2f); cut: %.3f / %.3f (sf %.2f), eccentricity change %.1f m\n",
                    n0, f0, sf0, n1, f1, bs->minSafetyFactor, bs->maxExcessEccM);
        range("cut: supports next to the cut, load growth", n1 / std::max(1e-6, n0), "x", 1.6, 20);
        // the uniform share of the lost supports' load raises every support alike; the overturning
        // moment adds to the near side and takes from the far one
        range("cut: load gained next to the cut vs on the far side", (n1 - n0) / std::max(1e-6, f1 - f0), "x", 1.5, 100);
        range("eccentricity change of the storey", bs->maxExcessEccM, "m", 3, 20);
        const StructuralStats& ss = r.sim->destruction().structural().stats();
        check(ss.toppleEvents == 0 && ss.dropEvents == 0, "centre of mass still over its supports: it stands", ss.toppleEvents + ss.dropEvents, "", 0, 0);
    }

    if (want('C')) {
        std::printf("\n[C] demolition wedge: the tower groans, leans on its hinge and topples (Medium)\n");
        Run r;
        if (!r.init(dir, Preset::Medium, 2, 1)) return 2;
        const world::Building& b = *r.b;
        int x0 = b.aabbMin[0] + (b.aabbMax[0] - b.aabbMin[0]) * 3 / 5;
        carveBox(r, x0, b.aabbMax[0], (b.aabbMin[1] + 2) * VS, (b.aabbMin[1] + 2) * VS + 12.0f);
        Watch w;
        step(r, w, 14.0f);
        const StructuralStats& ss = r.sim->destruction().structural().stats();
        const DestructionStats& ds = r.sim->destruction().stats();
        Vec3 d = w.bigComLast - w.bigCom0;
        std::printf("    groan %.2f s, block free %.2f s (%.0f t), hinges %d/%d, max tilt %.1f deg, travel (%.1f, %.1f, %.1f) m, max speed %.1f m/s\n",
                    w.firstGroan, w.firstBigPiece, w.bigMass / 1000, ds.hingesMade, ds.hingesReleased, w.bigMaxTilt, d.x, d.y, d.z, w.maxSpeed);
        check(ss.toppleEvents >= 1, "it topples (and may bring a neighbour down)", ss.toppleEvents, "", 1, 3);
        check(w.firstGroan >= 0 && w.firstGroan < w.firstBigPiece, "it groans before it lets go", w.firstBigPiece - w.firstGroan, "s", 0.01, 5);
        range("the block leaves as one piece", w.bigMass / 1000, "t", 15000, 40000);
        check(ds.hingesMade >= 1, "it turns on a hinge at the edge of its supports", ds.hingesMade, "", 1, 3);
        range("it topples over (largest tilt)", w.bigMaxTilt, "deg", 30, 180);
        range("towards the cut side (x travel)", d.x, "m", 8, 200);
        range("and nowhere else (|z| / x travel)", std::fabs(d.z) / std::max(1.0f, d.x), "", 0, 0.35);
        // (the top of a 90 m tower swinging down is the fastest thing in the scene: ~45 m/s falling,
        // more at the tip of the turn)
        range("no physics explosion (fastest body)", w.maxSpeed, "m/s", 0, 75);
        range("creaks and groans per second, at most", w.maxCreakRate, "/s", 0, 8);
    }

    if (want('D')) {
        std::printf("\n[D] tower cut through at a third of its height: the top drops and pancakes (default Low)\n");
        Run r;
        if (!r.init(dir, Preset::Low, -1, 0)) return 2;
        const world::Building& b = *r.b;
        int cutY = b.aabbMin[1] + (b.aabbMax[1] - b.aabbMin[1]) / 3;
        for (int z = b.aabbMin[2]; z < b.aabbMax[2]; z += 6)
            for (int x = b.aabbMin[0]; x < b.aabbMax[0]; x += 6) r.sim->destruction().carve(Vec3(x * VS, cutY * VS, z * VS), 1.8f, 2.5f, false);
        Watch w;
        step(r, w, 12.0f);
        const StructuralStats& ss = r.sim->destruction().structural().stats();
        const DestructionStats& ds = r.sim->destruction().stats();
        double mratio = ds.pancakeMomentumIn > 0 ? ds.pancakeMomentumOut / ds.pancakeMomentumIn : 0;
        std::printf("    groan %.2f s, block free %.2f s (%.0f t, e/mg %.1f m), pancake breaks %d, storeys crushed %d (arrested %d), %d transfers, momentum out/in %.3f, creaks %d groans %d\n",
                    w.firstGroan, w.firstBigPiece, w.bigMass / 1000, w.collapseEnergyPerKgM, ss.pancakeBreaks, ds.crushStoreys, ds.crushArrests, ds.pancakeTransfers, mratio, w.creaks, w.groans);
        check(ss.dropEvents == 1, "the block above the cut drops as one", ss.dropEvents, "", 1, 1);
        check(w.firstGroan >= 0 && w.firstGroan < w.firstBigPiece, "it groans before it drops", w.firstBigPiece - w.firstGroan, "s", 0.01, 3);
        range("block mass", w.bigMass / 1000, "t", 5000, 30000);
        range("its fall energy over m g (its height over the ground)", w.collapseEnergyPerKgM, "m", 20, 120);
        // progressive: storey after storey gives way under it (crushed whole, or its slabs punched out)
        // until what is left can take what is still coming down
        range("storeys crushed whole under the falling block", ds.crushStoreys, "", 1, 60);
        range("floors given way below it (storeys + slabs punched)", ds.crushStoreys + ss.pancakeBreaks, "", 5, 500);
        range("momentum carried on through the floors (out / in)", mratio, "", 0.5, 1.0);
        range("dust cloud of the block (size)", w.maxDust, "", 60, 140);
        range("ground rumble felt 60 m away", w.maxRumble, "", 0.2, 0.8);
        range("creaks and groans per second, at most", w.maxCreakRate, "/s", 0, 8);
        range("no physics explosion (fastest body)", w.maxSpeed, "m/s", 0, 45);

        std::printf("  ... settling\n");
        step(r, w, 6.0f);
        float tq = untilQuiet(r, w, 40.0f);
        std::printf("    the collapse is over %.1f s after the cut\n", 18.0f + tq);
        range("the collapse comes to an end (s after the cut)", 18.0f + tq, "s", 0, 55);
        step(r, w, 4.0f);
        Rest rest = restCheck(r, 3.0f);
        int mn[3] = {b.aabbMin[0] - 40, std::max(0, b.aabbMin[1] - 8), b.aabbMin[2] - 40};
        int mx[3] = {b.aabbMax[0] + 40, b.aabbMax[1] + 4, b.aabbMax[2] + 40};
        Islands is = floatingIslands(r, mn, mx);
        if (verbose) {
            const DestructionStats& ds = r.sim->destruction().stats();
            std::printf("      search: seeds queued %d, ends anchor %llu floating %llu capped %llu joined %llu deferred %llu unloaded %llu\n", ds.seedsQueued,
                        (unsigned long long)ds.endAnchor, (unsigned long long)ds.endFloating, (unsigned long long)ds.endCapped,
                        (unsigned long long)ds.endJoined, (unsigned long long)ds.endDeferred, (unsigned long long)ds.endUnloaded);
        }
        std::printf("    4 s later: %d bodies (%d awake, %d jittering, fastest resting %.2f m/s); floating islands %d (%d voxels, largest %d)\n",
                    rest.bodies, rest.awake, rest.jitter, rest.maxRestSpeed, is.islands, is.voxels, is.largest);
        check(is.islands == 0, "no floating islands left in the air", is.voxels, "voxels", 0, 0);
        check(rest.jitter == 0, "no jittering rubble", rest.jitter, "bodies", 0, 0);
    }

    if (want('E')) {
        std::printf("\n[E] demolition wedge at the default Low quality: same story, then it all settles\n");
        Run r;
        if (!r.init(dir, Preset::Low, -1, 1)) return 2;
        const world::Building& b = *r.b;
        int x0 = b.aabbMin[0] + (b.aabbMax[0] - b.aabbMin[0]) * 3 / 5;
        carveBox(r, x0, b.aabbMax[0], (b.aabbMin[1] + 2) * VS, (b.aabbMin[1] + 2) * VS + 12.0f);
        Watch w;
        step(r, w, 14.0f);
        const StructuralStats& ss = r.sim->destruction().structural().stats();
        Vec3 d = w.bigComLast - w.bigCom0;
        std::printf("    groan %.2f s, block free %.2f s (%.0f t), max tilt %.1f deg, travel x %.1f m\n", w.firstGroan, w.firstBigPiece, w.bigMass / 1000, w.bigMaxTilt, d.x);
        check(ss.toppleEvents >= 1, "it topples (and may bring a neighbour down)", ss.toppleEvents, "", 1, 3);
        range("it topples over (largest tilt)", w.bigMaxTilt, "deg", 30, 180);
        float tq = untilQuiet(r, w, 45.0f);
        std::printf("    the collapse is over %.1f s after the cut\n", 14.0f + tq);
        range("the collapse comes to an end (s after the cut)", 14.0f + tq, "s", 0, 60);
        const DestructionStats q0 = r.sim->destruction().stats();
        step(r, w, 4.0f);
        Rest rest = restCheck(r, 3.0f);
        if (verbose) {
            const DestructionStats& q1 = r.sim->destruction().stats();
            std::printf("      after quiet: +%llu voxels removed, +%llu pieces, +%llu baked, +%d sweeps, +%d crush storeys, +%d hinges released, sweeps pending %d\n",
                        (unsigned long long)(q1.voxelsRemoved - q0.voxelsRemoved), (unsigned long long)(q1.piecesSpawned - q0.piecesSpawned),
                        (unsigned long long)(q1.bodiesBaked - q0.bodiesBaked), q1.sweepsDone - q0.sweepsDone, q1.crushStoreys - q0.crushStoreys,
                        q1.hingesReleased - q0.hingesReleased, (int)r.sim->destruction().sweepsPending());
            std::printf("      search ends: +%llu anchor, +%llu floating, +%llu capped, +%llu joined, +%llu deferred, +%llu unloaded; seeds queued %d, detach jobs %d\n",
                        (unsigned long long)(q1.endAnchor - q0.endAnchor), (unsigned long long)(q1.endFloating - q0.endFloating),
                        (unsigned long long)(q1.endCapped - q0.endCapped), (unsigned long long)(q1.endJoined - q0.endJoined),
                        (unsigned long long)(q1.endDeferred - q0.endDeferred), (unsigned long long)(q1.endUnloaded - q0.endUnloaded), q1.seedsQueued,
                        q1.pendingDetachJobs);
        }
        int mn[3] = {b.aabbMin[0] - 40, std::max(0, b.aabbMin[1] - 8), b.aabbMin[2] - 40};
        int mx[3] = {b.aabbMax[0] + 360, b.aabbMax[1] + 4, b.aabbMax[2] + 40};
        Islands is = floatingIslands(r, mn, mx);
        std::printf("    4 s later: %d bodies (%d awake, %d jittering, fastest resting %.2f m/s); floating islands %d (%d voxels, largest %d)\n",
                    rest.bodies, rest.awake, rest.jitter, rest.maxRestSpeed, is.islands, is.voxels, is.largest);
        check(is.islands == 0, "no floating islands left in the air", is.voxels, "voxels", 0, 0);
        check(rest.jitter == 0, "no jittering rubble", rest.jitter, "bodies", 0, 0);
    }

    std::printf("\n=== collapsetest: %s (%d failures) ===\n", fails ? "FAILED" : "ALL PASSED", fails);
    return fails ? 1 : 0;
}
