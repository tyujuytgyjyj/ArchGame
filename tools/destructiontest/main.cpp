// Headless destruction / physics test-bed. Runs scripted scenarios on a
// generated world and checks invariants: no NaNs, no bodies tunnelling below
// the terrain, no exploding velocities, budgets respected, timings.
//
//   destructiontest <worldDir> [low|medium|high|ultra] [scenario...]
//
// Scenarios: collapse, blast, ram, barrage, edges, fire, all (default)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <thread>
#include <vector>

#include "core/Log.h"
#include "game/Simulation.h"
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include "game/Simulation.h"

using namespace ag;

static int gFailures = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            std::printf("  FAIL: " __VA_ARGS__);          \
            std::printf("\n");                            \
            ++gFailures;                                  \
        }                                                 \
    } while (0)

struct RunStats {
    float maxFrameMs = 0, sumFrameMs = 0;
    int frames = 0;
    int maxBodies = 0, maxDebris = 0;
    float maxSpeed = 0;
    float maxPhys = 0, maxDestr = 0, maxStream = 0;
    int belowGround = 0, nanBodies = 0;
};

static void simulate(Simulation& sim, const Vec3& focus, float seconds, RunStats& rs) {
    const float dt = 1.0f / 60.0f;
    int frames = (int)(seconds / dt);
    auto& D = sim.destruction();
    for (int i = 0; i < frames; ++i) {
        double t0 = nowSeconds();
        sim.update(dt, focus);
        double ms = (nowSeconds() - t0) * 1000.0;
        // pace like a real 60 Hz game so worker jobs get realistic wall-clock time
        double left = dt - (nowSeconds() - t0);
        if (left > 0) std::this_thread::sleep_for(std::chrono::microseconds((long long)(left * 1e6)));
        rs.maxFrameMs = std::max(rs.maxFrameMs, (float)ms);
        rs.sumFrameMs += (float)ms;
        rs.frames++;
        rs.maxBodies = std::max(rs.maxBodies, (int)D.bodies().size());
        rs.maxPhys = std::max(rs.maxPhys, sim.stats().physicsMs);
        rs.maxDestr = std::max(rs.maxDestr, sim.stats().destructionMs);
        rs.maxStream = std::max(rs.maxStream, sim.stats().streamMs);
        rs.maxDebris = std::max(rs.maxDebris, (int)D.debris().items().size());
        for (auto& kv : D.bodies()) {
            const VoxelBody& b = *kv.second;
            Vec3 com = b.toWorld(b.mass.com);
            if (!finite3(com) || !finite3(b.vel)) { rs.nanBodies++; continue; }
            rs.maxSpeed = std::max(rs.maxSpeed, length(b.vel));
            float ground = sim.terrain().height(com.x, com.z);
            // the lowest point of the body may touch the ground; its centre must stay above it
            if (com.y < ground - 1.5f && ground > sim.data().terrain.seaLevel) {
                if (!rs.belowGround)
                    std::printf("  body %u (%u voxels, %.0f kg) com (%.1f %.1f %.1f) ground %.1f vel (%.1f %.1f %.1f)\n", b.id,
                                b.mass.voxels, b.mass.mass, com.x, com.y, com.z, ground, b.vel.x, b.vel.y, b.vel.z);
                rs.belowGround++;
            }
        }
        if (getenv("AG_TRACE_BODIES") && (i % 30 == 0 || (sim.stats().physicsMs > 30.0f)))
            for (auto& kv : D.bodies()) {
                const VoxelBody& b = *kv.second;
                if (b.mass.voxels < 10000) continue;
                Vec3 com = b.toWorld(b.mass.com);
                auto& bi = sim.physics().bi();
                std::printf("    phys=%.1fms mt=%d jv=(%.2f %.2f %.2f) ", sim.stats().physicsMs, (int)bi.GetMotionType(b.body),
                            bi.GetLinearVelocity(b.body).GetX(), bi.GetLinearVelocity(b.body).GetY(), bi.GetLinearVelocity(b.body).GetZ());
                std::printf("t=%.2f body %u pos (%.1f %.1f %.1f) com (%.1f %.1f %.1f) localcom (%.1f %.1f %.1f) v %.2f active %d grid %dx%dx%d\n",
                            i * dt, b.id, b.pos.x, b.pos.y, b.pos.z, com.x, com.y, com.z, b.mass.com.x, b.mass.com.y, b.mass.com.z,
                            length(b.vel), (int)b.active, b.grid.sx, b.grid.sy, b.grid.sz);
            }
        D.fx().clear();
        D.debris().impacts().clear();
    }
}

static void report(const char* name, const RunStats& rs, Simulation& sim) {
    auto& st = sim.destruction().stats();
    std::printf("  %-10s frames=%d avg=%.2fms max=%.2fms bodies(max)=%d debris(max)=%d maxSpeed=%.1f pieces=%llu baked=%llu "
                "removed=%llu searches=%llu\n",
                name, rs.frames, rs.frames ? rs.sumFrameMs / rs.frames : 0.f, rs.maxFrameMs, rs.maxBodies, rs.maxDebris,
                rs.maxSpeed, (unsigned long long)st.piecesSpawned, (unsigned long long)st.bodiesBaked,
                (unsigned long long)st.voxelsRemoved, (unsigned long long)st.searches);
    std::printf("             max ms: physics %.1f destruction %.1f streaming/meshing %.1f\n", rs.maxPhys, rs.maxDestr, rs.maxStream);
    std::printf("             destruction phases max ms: contacts %.1f detach %.1f bodyjobs %.1f waits %.1f structure %.1f bodies %.1f fire %.1f debris %.1f\n",
                st.phaseMaxMs[0], st.phaseMaxMs[1], st.phaseMaxMs[2], st.phaseMaxMs[3], st.phaseMaxMs[4], st.phaseMaxMs[5],
                st.phaseMaxMs[6], st.phaseMaxMs[7]);
    std::printf("             search ends: anchor=%llu joined=%llu unloaded=%llu floating=%llu deferred=%llu capped=%llu largest=%d\n",
                (unsigned long long)st.endAnchor, (unsigned long long)st.endJoined, (unsigned long long)st.endUnloaded,
                (unsigned long long)st.endFloating, (unsigned long long)st.endDeferred, (unsigned long long)st.endCapped,
                st.largestSearch);
    CHECK(rs.nanBodies == 0, "%s: %d NaN body states", name, rs.nanBodies);
    CHECK(rs.belowGround == 0, "%s: %d body-frames below the terrain", name, rs.belowGround);
    CHECK(rs.maxSpeed < 90.0f, "%s: body speed %.1f m/s (exploding simulation)", name, rs.maxSpeed);
    CHECK(rs.maxDebris <= sim.settings().video.debrisLimit, "%s: debris %d over limit %d", name, rs.maxDebris,
          sim.settings().video.debrisLimit);
}

static const world::Building* tallest(const world::World& w, const Vec3& near, float within) {
    const world::Building* best = nullptr;
    for (const auto& b : w.buildings) {
        float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
        if (std::hypot(cx - near.x, cz - near.z) > within) continue;
        if (b.kind > 4) continue;   // tower/office/apartment/house/shop only
        if (!best || b.topY - b.baseY > best->topY - best->baseY) best = &b;
    }
    return best;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: destructiontest <worldDir> [low|medium|high|ultra] [collapse blast ram barrage edges fire]\n");
        return 2;
    }
    logInit("destructiontest.log");
    Settings settings;
    std::vector<std::string> scen;
    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "low") settings.applyPreset(Preset::Low);
        else if (a == "medium") settings.applyPreset(Preset::Medium);
        else if (a == "high") settings.applyPreset(Preset::High);
        else if (a == "ultra") settings.applyPreset(Preset::Ultra);
        else scen.push_back(a);
    }
    if (scen.empty()) scen = {"collapse", "slab", "blast", "ram", "barrage", "edges", "fire"};
    auto want = [&](const char* s) { return std::find(scen.begin(), scen.end(), s) != scen.end(); };
    std::printf("preset=%s renderDistance=%d debrisLimit=%d destruction=%d\n", presetName(settings.video.preset),
                settings.video.renderDistance, settings.video.debrisLimit, settings.video.destructionQuality);

    Simulation sim(settings);
    std::string err;
    double t0 = nowSeconds();
    if (!sim.init(argv[1], err)) { std::printf("load failed: %s\n", err.c_str()); return 1; }
    const world::World& W = sim.data();
    // pick the densest place: the centre of all buildings
    Vec3 centre;
    for (const auto& b : W.buildings) centre = centre + Vec3((b.x0 + b.x1) * 0.5f, 0, (b.z0 + b.z1) * 0.5f);
    centre = centre / (float)std::max<size_t>(1, W.buildings.size());
    const world::Building* tb = tallest(W, centre, 2000.0f);
    if (!tb) { std::printf("no building found\n"); return 1; }
    Vec3 focus((tb->x0 + tb->x1) * 0.5f, tb->baseY + 2, (tb->z0 + tb->z1) * 0.5f);
    sim.preload(focus, (float)settings.video.renderDistance);
    std::printf("loaded in %.2fs: %d chunks, %llu voxels, %d static bodies, %d terrain tiles\n", nowSeconds() - t0,
                sim.voxels().stats().loadedChunks, (unsigned long long)sim.voxels().stats().loadedVoxels,
                sim.physics().staticChunkBodies(), sim.stats().terrainTiles);
    std::printf("target building %u kind %u: %.0fx%.0f m, base %.1f top %.1f\n", tb->id, tb->kind, tb->x1 - tb->x0,
                tb->z1 - tb->z0, tb->baseY, tb->topY);
    auto& D = sim.destruction();

    if (want("collapse")) {
        std::printf("[collapse] demolition charges through every column of the tallest building\n");
        RunStats rs;
        uint64_t before = D.stats().voxelsRemoved;
        double c0 = nowSeconds();
        // a demolition-grade cut (power 3.5 also cuts steel) at 1st floor height
        float y = tb->baseY + 5.0f;
        for (float x = tb->x0 - 0.5f; x < tb->x1 + 1.0f; x += 1.6f)
            for (float z = tb->z0 - 0.5f; z < tb->z1 + 1.0f; z += 1.6f) D.carve(Vec3(x, y, z), 1.4f, 3.5f, true);
        std::printf("  carve %.1f ms, %llu voxels\n", (nowSeconds() - c0) * 1000.0,
                    (unsigned long long)(D.stats().voxelsRemoved - before));
        simulate(sim, focus, 12.0f, rs);
        if (getenv("AG_TRACE_BODIES"))
            for (auto& kv : D.bodies()) {
                const VoxelBody& b = *kv.second;
                if (b.mass.voxels < 10000) continue;
                {
                    auto& sys = sim.physics().system();
                    JPH::BodyLockRead lock(sys.GetBodyLockInterface(), b.body);
                    const JPH::Body& jb = lock.GetBody();
                    JPH::CollideShapeSettings cs;
                    cs.mMaxSeparationDistance = 0.02f;
                    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> col;
                    JPH::IgnoreSingleBodyFilter filter(b.body);
                    JPH::RMat44 xf = jb.GetCenterOfMassTransform();
                    JPH::RefConst<JPH::Shape> shape = jb.GetShape();
                    lock.ReleaseLock();
                    sys.GetNarrowPhaseQuery().CollideShape(shape, JPH::Vec3::sReplicate(1.0f), xf, cs, JPH::RVec3::sZero(), col,
                                                           JPH::BroadPhaseLayerFilter(), JPH::ObjectLayerFilter(), filter);
                    std::printf("    piece touches %zu contacts; is active %d gravityFactor? inv mass %g\n", col.mHits.size(),
                                (int)sim.physics().bi().IsActive(b.body), 1.0 / b.mass.mass);
                    std::map<int, int> hy;
                    for (auto& h : col.mHits) hy[(int)std::floor((float)h.mContactPointOn2.GetY() / 10.0f) * 10]++;
                    for (auto& kv2 : hy) std::printf("      contacts at y %d..%d: %d\n", kv2.first, kv2.first + 10, kv2.second);
                    for (size_t hi = 0; hi < col.mHits.size() && hi < 400; hi += 40) {
                        auto& h = col.mHits[hi];
                        Vec3 cp((float)h.mContactPointOn2.GetX(), (float)h.mContactPointOn2.GetY(), (float)h.mContactPointOn2.GetZ());
                        std::printf("      near (%.2f %.2f %.2f):", cp.x, cp.y, cp.z);
                        for (int dy = -1; dy <= 1; ++dy) for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                            int x = (int)std::floor(cp.x / VS + dx * 0.5f), y = (int)std::floor(cp.y / VS + dy * 0.5f), z = (int)std::floor(cp.z / VS + dz * 0.5f);
                            uint8_t v = sim.voxels().get(x, y, z);
                            if (v) std::printf(" [%d %d %d %s]", x, y, z, W.materials[W.palette[v].material].name.c_str());
                        }
                        std::printf("\n");
                    }
                    int shown = 0;
                    for (auto& h : col.mHits) {
                        if (shown++ > 12) break;
                        uint64_t ud = sim.physics().bi().GetUserData(h.mBodyID2);
                        std::printf("      tag %d depth %.3f at (%.1f %.1f %.1f) normal (%.2f %.2f %.2f)\n", (int)tagOf(ud), h.mPenetrationDepth,
                                    (float)h.mContactPointOn2.GetX(), (float)h.mContactPointOn2.GetY(), (float)h.mContactPointOn2.GetZ(),
                                    h.mPenetrationAxis.GetX(), h.mPenetrationAxis.GetY(), h.mPenetrationAxis.GetZ());
                    }
                }
                {
                    // trace support of the static voxel the piece touches
                    int sx = (int)std::floor(-300.5f / VS), sy = (int)std::floor(191.5f / VS), sz = (int)std::floor(592.5f / VS);
                    uint8_t v0 = sim.voxels().get(sx, sy, sz);
                    std::printf("    static voxel at probe: pal %u %s\n", v0, v0 ? W.materials[W.palette[v0].material].name.c_str() : "air");
                    // BFS toward lower y with the same rules, record parents
                    std::unordered_map<uint64_t, uint64_t> parent;
                    std::vector<std::vector<uint64_t>> bk(4096);
                    uint64_t start = packVoxel(sx, sy, sz);
                    if (v0) {
                        parent[start] = start;
                        bk[sy + 1024].push_back(start);
                        uint64_t found = 0;
                        size_t visited = 0;
                        for (int bi2 = 0; bi2 < 4096 && !found; ++bi2) {
                            while (!bk[bi2].empty() && !found) {
                                uint64_t k = bk[bi2].back(); bk[bi2].pop_back();
                                int x, y, z; unpackVoxel(k, x, y, z);
                                uint8_t v = sim.voxels().get(x, y, z);
                                ++visited;
                                float ground = sim.terrain().height((x + 0.5f) * VS, (z + 0.5f) * VS);
                                if (W.palette[v].material == 14 || y * VS <= ground + 0.3f) { found = k; break; }
                                const int nb[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
                                for (auto& o : nb) {
                                    uint64_t nk = packVoxel(x + o[0], y + o[1], z + o[2]);
                                    if (parent.count(nk) || !sim.voxels().get(x + o[0], y + o[1], z + o[2])) continue;
                                    parent[nk] = k;
                                    bk[std::clamp(y + o[1] + 1024, 0, 4095)].push_back(nk);
                                    if (y + o[1] + 1024 < bi2) bi2 = y + o[1] + 1024 - 1;
                                }
                            }
                        }
                        std::printf("    support search visited %zu, anchor %s\n", visited, found ? "found" : "NOT found");
                        if (found) {
                            // print a subsampled path
                            std::vector<uint64_t> path;
                            for (uint64_t k = found; ; k = parent[k]) { path.push_back(k); if (k == start) break; }
                            for (size_t i = 0; i < path.size(); i += std::max<size_t>(1, path.size() / 25)) {
                                int x, y, z; unpackVoxel(path[i], x, y, z);
                                uint8_t v = sim.voxels().get(x, y, z);
                                std::printf("      (%.2f %.2f %.2f) %s\n", x * VS, y * VS, z * VS, W.materials[W.palette[v].material].name.c_str());
                            }
                        }
                    }
                }
                // what is below the piece?
                for (int gx = 0; gx < b.grid.sx; gx += 20)
                    for (int gz = 0; gz < b.grid.sz; gz += 20) {
                        int gy = 0;
                        while (gy < b.grid.sy && !b.grid.at(gx, gy, gz)) ++gy;
                        if (gy >= b.grid.sy) continue;
                        Vec3 p = b.toWorld(Vec3(gx + 0.5f, (float)gy - 0.05f, gz + 0.5f) * b.grid.vs);
                        auto h = sim.physics().castRay(p, Vec3(0, -1, 0), 20.0f);
                        VoxelHit vh = sim.voxels().raycast(p, Vec3(0, -1, 0), 20.0f);
                        std::printf("    below (%d,%d): jolt %s tag %d dist %.2f | voxel %s dist %.2f pal %u (%s)\n", gx, gz,
                                    h.hit ? "hit" : "-", (int)tagOf(h.userData), h.t, vh.hit ? "hit" : "-", vh.t, vh.value,
                                    vh.hit ? W.materials[W.palette[vh.value].material].name.c_str() : "");
                    }
            }
        report("collapse", rs, sim);
        CHECK(D.stats().piecesSpawned > 0, "collapse: nothing detached");
    }
    if (want("slab")) {
        std::printf("[slab] remove a full 4 m slab at 40%% height: the top falls onto the bottom\n");
        RunStats rs;
        const world::Building* b2 = nullptr;
        for (const auto& b : W.buildings) {   // a mid-size tower different from the collapse target
            float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
            if (&b == tb || std::hypot(cx - focus.x, cz - focus.z) > 80 || b.topY - b.baseY < 40) continue;
            if (!b2 || b.topY - b.baseY < b2->topY - b2->baseY) b2 = &b;
        }
        if (!b2) b2 = tb;
        float y0 = b2->baseY + (b2->topY - b2->baseY) * 0.4f;
        int removedSlab = 0;
        for (int y = (int)(y0 / VS); y < (int)((y0 + 4.0f) / VS); ++y)
            for (int z = b2->aabbMin[2] - 2; z < b2->aabbMax[2] + 2; ++z)
                for (int x = b2->aabbMin[0] - 2; x < b2->aabbMax[0] + 2; ++x) {
                    uint8_t v = sim.voxels().get(x, y, z);
                    if (!v || W.palette[v].material == 14) continue;
                    sim.voxels().set(x, y, z, 0);
                    ++removedSlab;
                }
        // let destruction know (seeds above and below the cut)
        D.carve(Vec3((b2->x0 + b2->x1) * 0.5f, y0 + 2.0f, (b2->z0 + b2->z1) * 0.5f), 1.0f, 1.0f);
        for (float x = b2->x0; x <= b2->x1; x += 2.0f)
            for (float z = b2->z0; z <= b2->z1; z += 2.0f) D.carve(Vec3(x, y0 + 4.1f, z), 0.3f, 0.2f, false);
        std::printf("  building %u: %.0f m tall, slab at %.1f m, %d voxels removed\n", b2->id, b2->topY - b2->baseY, y0, removedSlab);
        simulate(sim, focus, 12.0f, rs);
        report("slab", rs, sim);
    }
    if (want("blast")) {
        std::printf("[blast] large explosions inside buildings\n");
        RunStats rs;
        int n = 0;
        for (const auto& b : W.buildings) {
            if (n >= 6) break;
            float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
            if (std::hypot(cx - focus.x, cz - focus.z) > settings.video.renderDistance - 20) continue;
            D.explode(Vec3(cx, b.baseY + 6, cz), 4.0f, 1.2f);
            ++n;
            simulate(sim, focus, 0.5f, rs);
        }
        simulate(sim, focus, 8.0f, rs);
        report("blast", rs, sim);
    }
    if (want("ram")) {
        std::printf("[ram] 3 t steel block at 60 m/s into a wall\n");
        RunStats rs;
        VoxelGrid g;
        g.vs = 0.25f;
        g.resize(8, 6, 16);
        uint8_t steel = 0;
        for (int i = 1; i < 256; ++i)
            if (W.palette[i].material == 5) { steel = (uint8_t)i; break; }
        std::fill(g.v.begin(), g.v.end(), steel ? steel : (uint8_t)1);
        uint64_t before = D.stats().voxelsRemoved;
        Vec3 target((tb->x0 + tb->x1) * 0.5f, tb->baseY + 10, tb->z0);
        Vec3 start = target + Vec3(0, 0.5f, -30.0f);
        uint32_t id = D.spawnBody(g, start, Quat(), Vec3(0, 0, 60), Vec3(), 1);
        CHECK(id != 0, "ram: body not created");
        simulate(sim, focus, 4.0f, rs);
        report("ram", rs, sim);
        std::printf("  voxels removed by impact: %llu\n", (unsigned long long)(D.stats().voxelsRemoved - before));
        CHECK(D.stats().voxelsRemoved > before, "ram: impact did not damage the wall");
    }
    if (want("barrage")) {
        std::printf("[barrage] 40 explosions in 4 seconds\n");
        RunStats rs;
        Rng r(77);
        for (int i = 0; i < 40; ++i) {
            const auto& b = W.buildings[r.next() % W.buildings.size()];
            float cx = r.range(b.x0, b.x1), cz = r.range(b.z0, b.z1);
            if (std::hypot(cx - focus.x, cz - focus.z) > settings.video.renderDistance - 10) { --i; continue; }
            D.explode(Vec3(cx, r.range(b.baseY, std::min(b.topY, b.baseY + 40)), cz), r.range(1.5f, 4.0f), 1.0f);
            simulate(sim, focus, 0.1f, rs);
        }
        simulate(sim, focus, 6.0f, rs);
        report("barrage", rs, sim);
    }
    if (want("edges")) {
        std::printf("[edges] explosions in the air, in water, in unloaded areas, at the map border\n");
        RunStats rs;
        D.explode(focus + Vec3(0, 300, 0), 5.0f, 1.0f);                 // empty air
        D.explode(Vec3(focus.x, -2.0f, -3500.0f), 3.0f, 1.0f);         // sea, far away / unloaded
        D.explode(Vec3(-4095.0f, 5.0f, -4095.0f), 6.0f, 3.0f);          // map corner
        D.explode(focus, 0.0f, 1.0f);                                  // zero radius
        D.bulletHit(focus + Vec3(0, 1, 0), Vec3(0, 0, 0.0001f), 1e6f);  // degenerate direction
        D.carve(focus + Vec3(0, 2, 0), 0.1f, 0.1f);
        simulate(sim, focus, 2.0f, rs);
        report("edges", rs, sim);
    }
    if (want("fire")) {
        std::printf("[fire] ignite wooden structures\n");
        RunStats rs;
        // build a wooden shed (4 x 3 x 4 m) on open ground next to the target and set it alight
        uint8_t wood = 0;
        for (int i = 1; i < 256; ++i)
            if (W.palette[i].material == 6) { wood = (uint8_t)i; break; }
        Vec3 spot((tb->x0 - 12.0f), 0, (tb->z0 + tb->z1) * 0.5f);
        spot.y = sim.terrain().height(spot.x, spot.z);
        int bx = (int)std::floor(spot.x / VS), by = (int)std::floor(spot.y / VS), bz = (int)std::floor(spot.z / VS);
        int placed = 0;
        for (int y = 0; y < 12; ++y)
            for (int z = 0; z < 16; ++z)
                for (int x = 0; x < 16; ++x) {
                    bool wall = x == 0 || z == 0 || x == 15 || z == 15 || y == 11;
                    if (wall && sim.voxels().set(bx + x, by + y, bz + z, wood)) ++placed;
                }
        std::printf("  placed %d wood voxels (palette %u)\n", placed, wood);
        spot = Vec3((bx + 8) * VS, (by + 2) * VS, bz * VS);
        D.ignite(spot, 3.0f);
        int maxBurning = 0;
        for (int i = 0; i < 20; ++i) {
            simulate(sim, focus, 0.5f, rs);
            maxBurning = std::max(maxBurning, (int)D.burning().size());
        }
        report("fire", rs, sim);
        std::printf("  max burning voxels %d (cap %d)\n", maxBurning, settings.budget().maxBurning);
        CHECK(maxBurning <= settings.budget().maxBurning, "fire: burning over cap");
    }
    D.flush();
    std::printf("final: bodies=%zu debris=%zu chunks=%d static bodies=%d jolt bodies=%d\n", D.bodies().size(),
                D.debris().items().size(), sim.voxels().stats().loadedChunks, sim.physics().staticChunkBodies(),
                sim.physics().totalBodies());
#ifdef __linux__
    if (FILE* f = std::fopen("/proc/self/status", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), f))
            if (std::strncmp(line, "VmHWM", 5) == 0) std::printf("peak memory: %s", line + 6);
        std::fclose(f);
    }
#endif
    std::printf("%s (%d failures)\n", gFailures ? "FAILED" : "PASSED", gFailures);
    logShutdown();
    return gFailures ? 1 : 0;
}
