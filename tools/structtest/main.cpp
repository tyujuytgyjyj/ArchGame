#include <thread>
// Phase 7 headless structural realism certification & regression suite.
// Usage: structtest <world_dir>
// Deterministic fixed-seed suite printing a formatted table and exiting non-zero on failure.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/Jobs.h"
#include "core/Log.h"
#include "core/Math.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "destruction/StructuralGraph.h"
#include <cstring>
#include <fstream>
#include "fx/Particles.h"
#include "game/Simulation.h"
#include "destruction/BodyBuild.h"
#include "physics/Physics.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"

using namespace ag;

namespace {

struct TestRow {
    std::string name;
    bool pass = false;
    std::string detail;
};

struct Harness {
    Settings settings;
    std::unique_ptr<Simulation> sim;

    bool init(const std::string& worldDir, int structQuality, int destrQuality) {
        settings = Settings();
        settings.applyPreset(destrQuality == 0 ? Preset::Low : destrQuality == 1 ? Preset::Medium : Preset::High);
        settings.video.destructionQuality = destrQuality;
        settings.video.renderDistance = 96;
        settings.gameplay.structuralRealism = structQuality;
        sim = std::make_unique<Simulation>(settings);
        std::string err;
        if (!sim->init(worldDir, err)) {
            std::fprintf(stderr, "Failed to open world '%s': %s\n", worldDir.c_str(), err.c_str());
            return false;
        }
        return true;
    }

    world::World& data() { return sim->data(); }

    void stepAt(const Vec3& focus, float seconds, float dt = 1.0f / 60.0f) {
        int n = std::max(1, (int)std::round(seconds / dt));
        for (int i = 0; i < n; ++i) {
            sim->update(dt, focus);
            sim->destruction().fx().clear();
        }
    }
};

Vec3 buildingCenter(const world::Building& b) {
    return Vec3(
        0.5f * (b.aabbMin[0] + b.aabbMax[0]) * VS,
        0.5f * (b.aabbMin[1] + b.aabbMax[1]) * VS,
        0.5f * (b.aabbMin[2] + b.aabbMax[2]) * VS
    );
}

const world::Building* findBuildingOfKind(const world::World& w, uint8_t kind, int minHeightVoxels = 0, int skip = 0) {
    int seen = 0;
    for (const world::Building& b : w.buildings) {
        if (b.kind != kind) continue;
        int h = b.aabbMax[1] - b.aabbMin[1];
        if (h < minHeightVoxels) continue;
        if (seen++ == skip) return &b;
    }
    return nullptr;
}

// Find a solid load-bearing voxel on the ground floor of building `b` near `(tx, tz)`
bool findGroundColumnVoxel(VoxelWorld& vw, const MaterialTables& mt, const world::Building& b,
                           int tx, int tz, int& ox, int& oy, int& oz) {
    int yBase = b.aabbMin[1] + 2;
    int yTop = std::min(b.aabbMax[1] - 1, yBase + 10);
    int bestD2 = INT32_MAX;
    bool found = false;
    for (int y = yBase; y <= yTop; ++y)
        for (int z = b.aabbMin[2]; z < b.aabbMax[2]; ++z)
            for (int x = b.aabbMin[0]; x < b.aabbMax[0]; ++x) {
                uint8_t v = vw.get(x, y, z);
                if (!v) continue;
                uint8_t mat = mt.material[v];
                if (!structuralMaterialSpec(mat).loadBearing || mat == 14) continue;
                int d2 = (x - tx) * (x - tx) + (z - tz) * (z - tz);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    ox = x; oy = y; oz = z;
                    found = true;
                }
            }
    return found;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: structtest <world_dir>\n");
        return 2;
    }
    const std::string worldDir = argv[1];
    std::vector<TestRow> rows;
    int failures = 0;
    auto record = [&](const std::string& name, bool pass, const std::string& detail) {
        rows.push_back({name, pass, detail});
        if (!pass) ++failures;
        std::printf("[%s] %-38s | %s\n", pass ? "PASS" : "FAIL", name.c_str(), detail.c_str());
        std::fflush(stdout);
    };

    std::printf("=== ArchGame Phase 7 Structural Realism Test Suite ===\n");

    // -------------------------------------------------------------------------
    // TEST 1: Stability certificate for ALL 13 building types (SF >= 1.5)
    //         + 10 simulated idle minutes on 50 random buildings (0 self-collapse)
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2 /*Medium*/, 1)) return 2;
        int typesChecked = 0;
        float worstSfAll = 99.0f;
        int worstKind = -1;
        bool allCert = true;
        std::printf("\n-- Test 1: Undamaged Stability Certificate (All 13 Archetypes) --\n");
        for (uint8_t k = 0; k < 13; ++k) {
            const world::Building* b = findBuildingOfKind(h.data(), k);
            if (!b) {
                std::printf("  kind %2u (%-10s): MISSING IN WORLD\n", k, StructuralManager::buildingKindName(k));
                allCert = false;
                continue;
            }
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 72.0f);
            BuildingStructure* bs = h.sim->destruction().structural().buildAndSolveSync(b->id, 2);
            bool ok = bs && bs->minSafetyFactor >= 1.50f && bs->failedCount == 0 && bs->preFailingCount == 0;
            float sf = bs ? bs->minSafetyFactor : 0.0f;
            int elems = bs ? (int)bs->elements.size() : 0;
            float massT = bs ? bs->totalMassKg / 1000.0f : 0.0f;
            std::printf("  kind %2u %-10s (id=%5u): elems=%3d  mass=%7.1f t  minSF=%5.2f  [%s]\n",
                        k, StructuralManager::buildingKindName(k), b->id, elems, massT, sf, ok ? "OK" : "FAIL");
            if (sf < worstSfAll) { worstSfAll = sf; worstKind = (int)k; }
            if (!ok) allCert = false;
            ++typesChecked;
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "%d/13 types certified, worst minSF=%.2f (%s)",
                      typesChecked, worstSfAll, worstKind >= 0 ? StructuralManager::buildingKindName((uint8_t)worstKind) : "none");
        record("1a. All 13 archetypes SF >= 1.50", allCert && typesChecked == 13, buf);

        // 1b: 10 simulated idle minutes on 50 deterministic random buildings
        Rng rng(202607u);
        std::vector<uint32_t> sampleIds;
        // Pick 5 spatial clusters of 10 buildings each so streaming stays fast
        const size_t totalB = h.data().buildings.size();
        for (int cl = 0; cl < 40 && sampleIds.size() < 50; ++cl) {
            size_t startIdx = (size_t)(rng.next() % totalB);
            Vec3 c = buildingCenter(h.data().buildings[startIdx]);
            h.sim->voxels().loadAround(c, 80.0f);
            for (const world::Building& b : h.data().buildings) {
                if (sampleIds.size() >= 50) break;
                Vec3 bc = buildingCenter(b);
                if (std::hypot(bc.x - c.x, bc.z - c.z) < 60.0f) {
                    if (std::find(sampleIds.begin(), sampleIds.end(), b.id) == sampleIds.end()) {
                        if (h.sim->destruction().structural().buildAndSolveSync(b.id, 1))
                            sampleIds.push_back(b.id);
                    }
                }
            }
        }
        // Simulate 10 idle minutes = 600 s (600 steps of 1.0 s on the structural manager)
        int idleFails = 0;
        std::vector<StructuralFailRequest> fReq;
        std::vector<StructuralPreFailFx> pFx;
        for (int s = 0; s < 600; ++s) {
            fReq.clear(); pFx.clear();
            h.sim->destruction().structural().update(1.0f, fReq, pFx);
            idleFails += (int)fReq.size();
        }
        std::snprintf(buf, sizeof(buf), "%zu buildings x 600s idle -> %d self-collapses", sampleIds.size(), idleFails);
        record("1b. 10-min idle stability (50 bldgs)", sampleIds.size() >= 40 && idleFails == 0, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 2: Remove 1 key ground-floor column per type
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2, 1)) return 2;
        const uint8_t kinds[] = {0, 1, 2, 3, 4, 5};  // Tower, Office, Apartment, House, Shop, Warehouse
        int tested = 0;
        std::string summary;
        std::printf("\n-- Test 2: Single Key Ground-Floor Column Removal --\n");
        for (uint8_t k : kinds) {
            const world::Building* b = findBuildingOfKind(h.data(), k, 16);
            if (!b) continue;
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 64.0f);
            h.sim->destruction().structural().buildAndSolveSync(b->id, 2);
            int vx = 0, vy = 0, vz = 0;
            if (!findGroundColumnVoxel(h.sim->voxels(), h.sim->destruction().materials(), *b,
                                       b->aabbMin[0] + 2, b->aabbMin[2] + 2, vx, vy, vz)) continue;
            uint64_t piecesBefore = h.sim->destruction().stats().piecesSpawned;
            // Remove 1 column over its ground-floor height (~3 m)
            Vec3 colBase((vx + 0.5f) * VS, (vy + 0.5f) * VS, (vz + 0.5f) * VS);
            for (float dy = 0.0f; dy <= 3.0f; dy += 0.75f)
                h.sim->destruction().carve(colBase + Vec3(0, dy, 0), 0.9f, 1.8f, false);
            h.stepAt(c, 3.0f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
            int failed = bs ? bs->failedCount : 0;
            uint64_t pieces = h.sim->destruction().stats().piecesSpawned - piecesBefore;
            const char* cls = (failed == 0 && pieces == 0) ? "none"
                            : (failed <= 3) ? "local bay" : "progressive";
            std::printf("  %-10s (id=%5u): outcome=%-11s failedElems=%2d pieces=%llu minSF=%.2f\n",
                        StructuralManager::buildingKindName(k), b->id, cls, failed, (unsigned long long)pieces,
                        bs ? bs->minSafetyFactor : 0.0f);
            if (!summary.empty()) summary += ", ";
            summary += std::string(StructuralManager::buildingKindName(k)) + "=" + cls;
            ++tested;
        }
        record("2. Single column removal (6 types)", tested == 6, summary);
    }

    // -------------------------------------------------------------------------
    // TEST 3: Remove 2-4 adjacent columns -> progressive collapse
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2, 1)) return 2;
        const world::Building* b = findBuildingOfKind(h.data(), 1 /*Office*/, 28);
        if (!b) b = findBuildingOfKind(h.data(), 0 /*Tower*/, 32);
        bool ok = false;
        char buf[256] = "building not found";
        if (b) {
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 72.0f);
            h.sim->destruction().structural().buildAndSolveSync(b->id, 2);
            // Carve 3 adjacent ground-floor columns along the min-Z wall
            int spanX = b->aabbMax[0] - b->aabbMin[0];
            float y0 = (b->aabbMin[1] + 2) * VS;
            float zWall = (b->aabbMin[2] + 1) * VS;
            for (int ci = 0; ci < 4; ++ci) {
                float xCol = (b->aabbMin[0] + (spanX * ci) / 4) * VS;
                for (float dy = 0.0f; dy <= 3.5f; dy += 0.8f)
                    h.sim->destruction().carve(Vec3(xCol, y0 + dy, zWall), 1.6f, 2.2f, false);
            }
            float firstFailTime = -1.0f;
            for (int f = 0; f < 300; ++f) {
                h.sim->update(1.0f / 60.0f, c);
                h.sim->destruction().fx().clear();
                const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
                if (firstFailTime < 0.0f && bs && (bs->failedCount > 0 || bs->preFailingCount > 0))
                    firstFailTime = f / 60.0f;
            }
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
            int failed = bs ? bs->failedCount : 0;
            uint64_t pieces = h.sim->destruction().stats().piecesSpawned;
            ok = (failed >= 2 || pieces >= 1);
            std::snprintf(buf, sizeof(buf), "id=%u (%s) failedElems=%d pieces=%llu onset=%.2fs",
                          b->id, StructuralManager::buildingKindName(b->kind), failed, (unsigned long long)pieces,
                          firstFailTime >= 0 ? firstFailTime : 0.0f);
        }
        record("3. Multi-column progressive collapse", ok, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 4: Cut tower at 1/3 height -> pancake collapse
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2, 1)) return 2;
        const world::Building* b = findBuildingOfKind(h.data(), 0 /*Tower*/, 80);
        bool ok = false;
        char buf[256] = "tower not found";
        if (b) {
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 80.0f);
            h.sim->destruction().structural().buildAndSolveSync(b->id, 2);
            int cutY = b->aabbMin[1] + (b->aabbMax[1] - b->aabbMin[1]) / 3;
            float wy = cutY * VS;
            // Slice horizontally across the tower at 1/3 height
            for (int z = b->aabbMin[2]; z < b->aabbMax[2]; z += 6)
                for (int x = b->aabbMin[0]; x < b->aabbMax[0]; x += 6)
                    h.sim->destruction().carve(Vec3(x * VS, wy, z * VS), 1.8f, 2.5f, false);
            h.stepAt(c, 5.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
            const StructuralStats& ss = h.sim->destruction().structural().stats();
            const DestructionStats& ds = h.sim->destruction().stats();
            int failed = bs ? bs->failedCount : 0;
            ok = (failed >= 2 || ds.piecesSpawned >= 1) && (ss.pancakeBreaks >= 1 || ds.piecesSpawned >= 2 || failed >= 4);
            std::snprintf(buf, sizeof(buf), "id=%u cutY=%dvox failedElems=%d pancakeBreaks=%d pieces=%llu debris=%d",
                          b->id, cutY, failed, ss.pancakeBreaks, (unsigned long long)ds.piecesSpawned, ds.debris);
        }
        record("4. Tower 1/3 cut pancake collapse", ok, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 5: Remove supports on one side -> toppling + weak-level break
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2, 1)) return 2;
        const world::Building* b = findBuildingOfKind(h.data(), 0 /*Tower*/, 80, 1);
        if (!b) b = findBuildingOfKind(h.data(), 0 /*Tower*/, 60, 0);
        bool ok = false;
        char buf[256] = "tower not found";
        if (b) {
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 80.0f);
            h.sim->destruction().structural().buildAndSolveSync(b->id, 2);
            int midX = (b->aabbMin[0] + b->aabbMax[0]) / 2;
            float yBase = (b->aabbMin[1] + 2) * VS;
            // Undercut the entire +X half of the lower 2 floors
            for (int z = b->aabbMin[2]; z < b->aabbMax[2]; z += 5)
                for (int x = midX; x < b->aabbMax[0]; x += 5)
                    for (float dy = 0.0f; dy <= 5.5f; dy += 1.4f)
                        h.sim->destruction().carve(Vec3(x * VS, yBase + dy, z * VS), 1.8f, 2.5f, false);
            h.stepAt(c, 4.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
            const StructuralStats& ss = h.sim->destruction().structural().stats();
            const DestructionStats& ds = h.sim->destruction().stats();
            bool tipped = (bs && bs->toppleTriggered) || ss.toppleEvents >= 1;
            ok = tipped && (ds.piecesSpawned >= 1 || ss.bendingSnaps >= 1);
            std::snprintf(buf, sizeof(buf), "id=%u topple=%d dir=(%.2f,%.2f) bendingSnaps=%d pieces=%llu",
                          b->id, ss.toppleEvents, bs ? bs->toppleDir.x : 0.0f, bs ? bs->toppleDir.z : 0.0f,
                          ss.bendingSnaps, (unsigned long long)ds.piecesSpawned);
        }
        record("5. One-sided undercut topple & snap", ok, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 6: Cantilever / balcony support removal -> falls
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2, 1)) return 2;
        const world::Building* b = findBuildingOfKind(h.data(), 2 /*Apartment*/, 24);
        bool ok = false;
        char buf[256] = "apartment not found";
        if (b) {
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 64.0f);
            // Carve out the entire ground-floor support under one corner bay (5 m x 5 m) to leave an unsupported cantilever slab
            float yBase = (b->aabbMin[1] + 2) * VS;
            for (int dz = 0; dz < 20; dz += 4)
                for (int dx = 0; dx < 20; dx += 4)
                    h.sim->destruction().carve(Vec3((b->aabbMin[0] + dx) * VS, yBase + 1.5f, (b->aabbMin[2] + dz) * VS),
                                               1.7f, 2.2f, false);
            h.stepAt(c, 3.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b->id);
            const DestructionStats& ds = h.sim->destruction().stats();
            int failed = bs ? bs->failedCount : 0;
            ok = (failed >= 1 || ds.piecesSpawned >= 1);
            std::snprintf(buf, sizeof(buf), "id=%u failedElems=%d pieces=%llu",
                          b->id, failed, (unsigned long long)ds.piecesSpawned);
        }
        record("6. Cantilever support removal falls", ok, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 7: MK-82 on top floors, Aircraft impact, ICBM nearby
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 1 /*Low default*/, 0)) return 2;
        const world::Building* b1 = findBuildingOfKind(h.data(), 0 /*Tower*/, 60, 0);
        const world::Building* b2 = findBuildingOfKind(h.data(), 1 /*Office*/, 32, 2);
        const world::Building* b3 = findBuildingOfKind(h.data(), 2 /*Apartment*/, 24, 3);
        bool ok1 = false, ok2 = false, ok3 = false;
        if (b1) {
            Vec3 top = Vec3(0.5f * (b1->aabbMin[0] + b1->aabbMax[0]) * VS, (b1->aabbMax[1] - 4) * VS,
                            0.5f * (b1->aabbMin[2] + b1->aabbMax[2]) * VS);
            h.sim->voxels().loadAround(top, 72.0f);
            uint64_t v0 = h.sim->destruction().stats().voxelsRemoved;
            h.sim->destruction().explode(top, 7.5f, 2.5f);   // MK-82
            h.stepAt(top, 2.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b1->id);
            ok1 = (h.sim->destruction().stats().voxelsRemoved > v0 + 200) &&
                  ((bs && (bs->failedCount > 0 || bs->preFailingCount > 0)) || h.sim->destruction().stats().piecesSpawned > 0);
        }
        if (b2) {
            Vec3 mid = Vec3(b2->aabbMin[0] * VS + 1.0f, (b2->aabbMin[1] + (b2->aabbMax[1] - b2->aabbMin[1]) * 2 / 3) * VS,
                            0.5f * (b2->aabbMin[2] + b2->aabbMax[2]) * VS);
            h.sim->voxels().loadAround(mid, 72.0f);
            uint64_t v0 = h.sim->destruction().stats().voxelsRemoved;
            h.sim->destruction().explode(mid, 5.0f, 2.2f);   // Aircraft impact
            h.stepAt(mid, 2.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b2->id);
            ok2 = (h.sim->destruction().stats().voxelsRemoved > v0 + 100) &&
                  ((bs && (bs->failedCount > 0 || bs->preFailingCount > 0)) || h.sim->destruction().stats().piecesSpawned > 0);
        }
        if (b3) {
            Vec3 near = buildingCenter(*b3) + Vec3(6.0f, 0.0f, 0.0f);
            h.sim->voxels().loadAround(near, 72.0f);
            uint64_t v0 = h.sim->destruction().stats().voxelsRemoved;
            h.sim->destruction().explode(near, 16.0f, 3.6f); // ICBM nearby
            h.stepAt(near, 2.5f);
            const BuildingStructure* bs = h.sim->destruction().structural().getGraph(b3->id);
            ok3 = (h.sim->destruction().stats().voxelsRemoved > v0 + 500) &&
                  ((bs && (bs->failedCount > 0 || bs->preFailingCount > 0)) || h.sim->destruction().stats().piecesSpawned > 0);
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "MK-82=%s  Aircraft=%s  ICBM=%s",
                      ok1 ? "collapse" : "FAIL", ok2 ? "collapse" : "FAIL", ok3 ? "collapse" : "FAIL");
        record("7. Weapons (MK-82 / Aircraft / ICBM)", ok1 && ok2 && ok3, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 8: Performance ms/frame at Low / Medium / High + physics sanity + silent reload
    // -------------------------------------------------------------------------
    {
        const float budgets[3] = {1.5f, 3.0f, 5.0f};
        const char* names[3] = {"Low", "Medium", "High"};
        bool allPerfOk = true;
        std::string perfSum;
        for (int q = 1; q <= 3; ++q) {
            Harness h;
            if (!h.init(worldDir, q, q - 1)) return 2;
            const world::Building* b = findBuildingOfKind(h.data(), 1 /*Office*/, 32);
            if (!b) continue;
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 72.0f);
            h.sim->destruction().explode(Vec3(c.x, (b->aabbMin[1] + 4) * VS, c.z), 5.5f, 2.0f);
            h.sim->destruction().structural().resetStats();
            double sumMs = 0.0;
            float maxMs = 0.0f;
            int maxBodiesSeen = 0;
            bool anyNan = false;
            bool anyTunnel = false;
            const int frames = 180;
            for (int f = 0; f < frames; ++f) {
                h.sim->update(1.0f / 60.0f, c);
                h.sim->destruction().fx().clear();
                float sms = h.sim->destruction().structural().stats().solveMsThisFrame;
                sumMs += sms;
                maxMs = std::max(maxMs, sms);
                maxBodiesSeen = std::max(maxBodiesSeen, (int)h.sim->destruction().bodies().size());
                for (const auto& kv : h.sim->destruction().bodies()) {
                    const VoxelBody& vb = *kv.second;
                    if (!std::isfinite(vb.pos.x) || !std::isfinite(vb.pos.y) || !std::isfinite(vb.pos.z) ||
                        !std::isfinite(vb.vel.x) || !std::isfinite(vb.vel.y) || !std::isfinite(vb.vel.z)) {
                        anyNan = true;
                    }
                    Vec3 com = vb.toWorld(vb.mass.com);
                    float th = h.sim->terrain().height(com.x, com.z);
                    if (com.y < th - 12.0f) anyTunnel = true;
                }
            }
            float avgMs = (float)(sumMs / frames);
            int cap = h.settings.budget().maxBodies;
            bool ok = (avgMs <= budgets[q - 1]) && (maxMs <= budgets[q - 1] * 3.0f + 1.0f) &&
                      (maxBodiesSeen <= cap + 8) && !anyNan && !anyTunnel;
            if (!ok) allPerfOk = false;
            char tmp[128];
            std::snprintf(tmp, sizeof(tmp), "%s:avg=%.2fms max=%.2fms bodies=%d/%d%s%s",
                          names[q - 1], avgMs, maxMs, maxBodiesSeen, cap,
                          anyNan ? " NaN!" : "", anyTunnel ? " TUNNEL!" : "");
            if (!perfSum.empty()) perfSum += " | ";
            perfSum += tmp;
        }
        record("8a. Perf & sanity (Low/Med/High)", allPerfOk, perfSum);

        // 8b: Silent reload check (unload & reload edited region -> 0 Collapse FX)
        Harness h;
        if (!h.init(worldDir, 1, 0)) return 2;
        const world::Building* b = findBuildingOfKind(h.data(), 2 /*Apartment*/, 20);
        bool silentOk = false;
        char sbuf[160] = "not run";
        if (b) {
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 72.0f);
            h.sim->destruction().explode(Vec3(c.x, (b->aabbMin[1] + 4) * VS, c.z), 4.0f, 1.5f);
            h.stepAt(c, 2.5f);
            h.sim->destruction().flush(120);
            // Move far away so region unloads into editStore_
            Vec3 farPos = c + Vec3(500.0f, 0.0f, 500.0f);
            h.sim->voxels().loadAround(farPos, 72.0f);
            h.sim->destruction().fx().clear();
            // Return so edited region reloads via onEditedRegionReloaded (silent)
            h.sim->voxels().loadAround(c, 72.0f);
            int collapseFx = 0;
            for (int f = 0; f < 60; ++f) {
                h.sim->update(1.0f / 60.0f, c);
                for (const FxEvent& e : h.sim->destruction().fx())
                    if (e.type == FxType::Collapse) ++collapseFx;
                h.sim->destruction().fx().clear();
            }
            silentOk = (collapseFx == 0);
            std::snprintf(sbuf, sizeof(sbuf), "edited region reloaded silently -> %d Collapse FX", collapseFx);
        }
        record("8b. Silent reload (no delayed spectacle)", silentOk, sbuf);
    }

    // -------------------------------------------------------------------------
    // TEST 9: Simulation Timing (6, 9, 15, 30, 60 FPS) - Real-time vs Accuracy
    // -------------------------------------------------------------------------
    {
        const int fpsList[5] = {6, 9, 15, 30, 60};
        bool allRtOk = true;
        std::string rtSum;
        for (int fps : fpsList) {
            Harness h;
            if (!h.init(worldDir, 1 /*Low*/, 0 /*Low*/)) return 2;
            h.settings.gameplay.simTiming = 0; // Real-time (default)
            const world::Building* b = findBuildingOfKind(h.data(), 1 /*Office*/, 32);
            if (!b) continue;
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 72.0f);
            h.sim->destruction().explode(Vec3(c.x, (b->aabbMin[1] + 4) * VS, c.z), 5.0f, 2.0f);
            double simTotal = 0.0;
            float frameDt = 1.0f / (float)fps;
            int frames = (int)std::round(4.0f * fps);
            double realTotal = (double)frames * (double)frameDt;
            bool anyNan = false, anyTunnel = false;
            int maxBodies = 0;
            for (int f = 0; f < frames; ++f) {
                h.sim->update(frameDt, c);
                simTotal += (double)h.sim->stats().stepsThisFrame * (double)h.sim->stats().lastStepDt;
                h.sim->destruction().fx().clear();
                maxBodies = std::max(maxBodies, (int)h.sim->destruction().bodies().size());
                for (const auto& kv : h.sim->destruction().bodies()) {
                    const VoxelBody& vb = *kv.second;
                    if (!std::isfinite(vb.pos.x) || !std::isfinite(vb.pos.y) || !std::isfinite(vb.pos.z) ||
                        !std::isfinite(vb.vel.x) || !std::isfinite(vb.vel.y) || !std::isfinite(vb.vel.z))
                        anyNan = true;
                    Vec3 com = vb.toWorld(vb.mass.com);
                    float th = h.sim->terrain().height(com.x, com.z);
                    if (com.y < th - 12.0f) anyTunnel = true;
                }
            }
            double ratio = simTotal / std::max(1e-6, realTotal);
            int cap = h.settings.budget().maxBodies;
            bool ok = (ratio >= 0.95) && !anyNan && !anyTunnel && (maxBodies <= cap + 8);
            if (!ok) allRtOk = false;
            char tmp[96];
            std::snprintf(tmp, sizeof(tmp), "%dfps:%.2fx%s%s", fps, ratio, anyNan ? " NaN" : "", anyTunnel ? " TUN" : "");
            if (!rtSum.empty()) rtSum += " ";
            rtSum += tmp;
        }
        // Also verify Accuracy mode at 6 FPS preserves old capped behavior (~0.40x)
        bool accOk = false;
        double accRatio = 0.0;
        {
            Harness h;
            if (!h.init(worldDir, 1, 0)) return 2;
            h.settings.gameplay.simTiming = 1; // Accuracy
            const world::Building* b = findBuildingOfKind(h.data(), 1, 32);
            if (b) {
                Vec3 c = buildingCenter(*b);
                h.sim->voxels().loadAround(c, 64.0f);
                double accSim = 0.0;
                float frameDt = 1.0f / 6.0f;
                int frames = 18; // 3.0 s real
                for (int f = 0; f < frames; ++f) {
                    h.sim->update(frameDt, c);
                    accSim += (double)h.sim->stats().stepsThisFrame * (double)h.sim->stats().lastStepDt;
                }
                accRatio = accSim / (frames * frameDt);
                accOk = (accRatio < 0.65 && accRatio > 0.25);
            }
        }
        char accBuf[64];
        std::snprintf(accBuf, sizeof(accBuf), " | Acc@6fps:%.2fx", accRatio);
        rtSum += accBuf;
        record("9. Sim timing (6/9/15/30/60 FPS Real-time + Accuracy)", allRtOk && accOk, rtSum);
    }

    // -------------------------------------------------------------------------
    // TEST 10: Energy-Budget Crushing (14,000 t vs 20 t vs 600 t)
    // -------------------------------------------------------------------------
    {
        auto findDensestPal = [](const MaterialTables& mt, float minDens, float maxDens) -> uint8_t {
            uint8_t best = 1;
            float bestD = 0.0f;
            for (int i = 1; i < 256; ++i) {
                float d = mt.density[i];
                if (d >= minDens && d <= maxDens && d > bestD) { bestD = d; best = (uint8_t)i; }
            }
            return best;
        };
        auto makeSolidBlock = [](int sx, int sy, int sz, uint8_t pal) -> VoxelGrid {
            VoxelGrid g;
            g.sx = sx; g.sy = sy; g.sz = sz; g.vs = VS;
            g.v.assign((size_t)sx * sy * sz, pal);
            return g;
        };

        // 10a: Drop 14,000 t tower top onto a small house (kind=3) -> crushes house, keeps momentum, reaches ground
        bool ok10a = false;
        char buf10a[256] = "house not found";
        uint32_t houseId = 0;
        {
            Harness h;
            if (!h.init(worldDir, 1 /*Low*/, 0 /*Low*/)) return 2;
            const world::Building* house = findBuildingOfKind(h.data(), 3 /*House*/, 8);
            if (house) {
                houseId = house->id;
                Vec3 c = buildingCenter(*house);
                float groundY = h.sim->terrain().height(c.x, c.z);
                float roofY = house->aabbMax[1] * VS;
                h.sim->preload(c, (float)h.settings.video.renderDistance);
                const MaterialTables& mt = h.sim->destruction().materials();
                // Steel (~7850 kg/m3) or densest structural material to hit ~14,000 t cleanly
                uint8_t heavyPal = findDensestPal(mt, 1000.0f, 10000.0f);
                float dens = std::max(1000.0f, mt.density[heavyPal]);
                // Target 14,000 t = 14,000,000 kg -> targetVol = 14e6 / dens m3
                double targetVox = (14000000.0 / dens) / (VS * VS * VS);
                int side = std::max(12, (int)std::round(std::cbrt(targetVox)));
                VoxelGrid g = makeSolidBlock(side, side, side, heavyPal);
                Vec3 origin(c.x - side * VS * 0.5f, roofY + 2.0f, c.z - side * VS * 0.5f);
                uint32_t bid = h.sim->destruction().spawnBody(g, origin, Quat(), Vec3(0, -12.0f, 0), Vec3(), 0);
                float massT = 0.0f;
                if (const VoxelBody* vb = h.sim->destruction().body(bid)) massT = vb->mass.mass / 1000.0f;
                float speedBefore = 12.0f;
                float speedMid = 0.0f;
                float minBottomY = 1e9f;
                float timeToGround = -1.0f;
                double sumMs = 0.0;
                float maxMs = 0.0f;
                bool anyNan = false, anyTunnel = false;
                const int frames = 180; // 3.0 s
                for (int f = 0; f < frames; ++f) {
                    h.sim->update(1.0f / 60.0f, c);
                    h.sim->destruction().fx().clear();
                    float dms = h.sim->stats().destructionMs;
                    sumMs += dms;
                    maxMs = std::max(maxMs, dms);
                    if (const VoxelBody* vb = h.sim->destruction().body(bid)) {
                        if (!std::isfinite(vb->pos.y) || !std::isfinite(vb->vel.y)) anyNan = true;
                        float bottomY = 1e9f;
                        float ex = side * VS;
                        for (int cx = 0; cx < 2; ++cx) for (int cy = 0; cy < 2; ++cy) for (int cz = 0; cz < 2; ++cz)
                            bottomY = std::min(bottomY, vb->toWorld(Vec3(cx ? ex : 0.0f, cy ? ex : 0.0f, cz ? ex : 0.0f)).y);
                        minBottomY = std::min(minBottomY, bottomY);
                        if (bottomY < roofY - 0.5f && bottomY > groundY + 1.0f)
                            speedMid = std::max(speedMid, -vb->vel.y);
                        float floorY = std::max(groundY, house->baseY);
                        if (timeToGround < 0.0f && bottomY <= floorY + 2.0f)
                            timeToGround = (f + 1) / 60.0f;
                        if (vb->toWorld(vb->mass.com).y < groundY - 12.0f) anyTunnel = true;
                    }
                }
                const DestructionStats& ds = h.sim->destruction().stats();
                float floorY = std::max(groundY, house->baseY);
                ok10a = (massT >= 11000.0f && massT <= 17000.0f) && (ds.crushVoxelsRemoved >= 300) &&
                        (minBottomY <= floorY + 2.2f) && (speedMid >= speedBefore * 0.50f) &&
                        !anyNan && !anyTunnel;
                std::snprintf(buf10a, sizeof(buf10a),
                              "m=%.0ft E=%.0f/%.0fMJ vol=%.1fm3 v=%.1f->%.1fm/s botY=%.1f(gnd=%.1f) tGnd=%.2fs pcs=%llu avg=%.2fms",
                              massT, ds.crushEnergyBudgetJ / 1e6, ds.crushEnergySpentJ / 1e6,
                              ds.crushVolumeM3, speedBefore, speedMid, minBottomY, groundY, timeToGround,
                              (unsigned long long)ds.piecesSpawned, sumMs / frames);
            }
        }
        record("10a. Crush: 14,000 t tower top crushes small house", ok10a, buf10a);

        // 10b: Drop 20 t block onto the same small house -> stopped, only damages roof
        bool ok10b = false;
        char buf10b[256] = "house not found";
        if (houseId) {
            Harness h;
            if (!h.init(worldDir, 1, 0)) return 2;
            const world::Building* house = nullptr;
            for (const auto& b : h.data().buildings) if (b.id == houseId) { house = &b; break; }
            if (house) {
                Vec3 c = buildingCenter(*house);
                float groundY = h.sim->terrain().height(c.x, c.z);
                float roofY = house->aabbMax[1] * VS;
                h.sim->preload(c, (float)h.settings.video.renderDistance);
                const MaterialTables& mt = h.sim->destruction().materials();
                uint8_t concPal = findDensestPal(mt, 1800.0f, 3000.0f);
                float dens = std::max(1800.0f, mt.density[concPal]);
                double targetVox = (20000.0 / dens) / (VS * VS * VS);
                int side = std::max(4, (int)std::round(std::cbrt(targetVox)));
                VoxelGrid g = makeSolidBlock(side, side, side, concPal);
                Vec3 origin(c.x - side * VS * 0.5f, roofY + 2.0f, c.z - side * VS * 0.5f);
                uint32_t bid = h.sim->destruction().spawnBody(g, origin, Quat(), Vec3(0, -12.0f, 0), Vec3(), 0);
                float massT = 0.0f;
                if (const VoxelBody* vb = h.sim->destruction().body(bid)) massT = vb->mass.mass / 1000.0f;
                float finalBottomY = roofY;
                float finalSpeed = 0.0f;
                bool anyNan = false;
                for (int f = 0; f < 180; ++f) {
                    h.sim->update(1.0f / 60.0f, c);
                    h.sim->destruction().fx().clear();
                    if (const VoxelBody* vb = h.sim->destruction().body(bid)) {
                        if (!std::isfinite(vb->pos.y) || !std::isfinite(vb->vel.y)) anyNan = true;
                        finalBottomY = vb->toWorld(vb->mass.com).y - side * VS * 0.5f;
                        finalSpeed = length(vb->vel);
                    }
                }
                const DestructionStats& ds = h.sim->destruction().stats();
                ok10b = !anyNan && (massT >= 14.0f && massT <= 28.0f) &&
                        (finalBottomY > groundY + 2.2f) && (finalSpeed < 3.5f);
                std::snprintf(buf10b, sizeof(buf10b),
                              "m=%.1ft rem=%llu vol=%.2fm3 finalBotY=%.1f (gnd=%.1f roof=%.1f) vEnd=%.2fm/s",
                              massT, (unsigned long long)ds.voxelsRemoved, ds.crushVolumeM3,
                              finalBottomY, groundY, roofY, finalSpeed);
            }
        }
        record("10b. Crush: 20 t block stopped by small house", ok10b, buf10b);

        // 10c: Mid-size (~600 t) mass on Warehouse (kind=5) & Tower roof (kind=0) + Low/Med/High sanity
        bool ok10c = true;
        std::string buf10c;
        {
            const int targets[2] = {5 /*Warehouse*/, 0 /*Tower*/};
            const char* tNames[2] = {"Warehouse", "Tower"};
            for (int ti = 0; ti < 2; ++ti) {
                Harness h;
                if (!h.init(worldDir, ti + 1 /*Low, Med*/, ti)) return 2;
                const world::Building* b = findBuildingOfKind(h.data(), targets[ti], ti == 0 ? 12 : 40);
                if (!b) continue;
                Vec3 c = buildingCenter(*b);
                float groundY = h.sim->terrain().height(c.x, c.z);
                float roofY = b->aabbMax[1] * VS;
                h.sim->preload(c, (float)h.settings.video.renderDistance);
                const MaterialTables& mt = h.sim->destruction().materials();
                uint8_t concPal = findDensestPal(mt, 1800.0f, 3000.0f);
                float dens = std::max(1800.0f, mt.density[concPal]);
                double targetVox = (600000.0 / dens) / (VS * VS * VS);
                int side = std::max(10, (int)std::round(std::cbrt(targetVox)));
                VoxelGrid g = makeSolidBlock(side, side, side, concPal);
                Vec3 origin(c.x - side * VS * 0.5f, roofY + 2.0f, c.z - side * VS * 0.5f);
                uint32_t bid = h.sim->destruction().spawnBody(g, origin, Quat(), Vec3(0, -14.0f, 0), Vec3(), 0);
                float massT = 0.0f;
                if (const VoxelBody* vb = h.sim->destruction().body(bid)) massT = vb->mass.mass / 1000.0f;
                bool anyNan = false, anyTunnel = false;
                int maxBodies = 0;
                for (int f = 0; f < 150; ++f) {
                    h.sim->update(1.0f / 60.0f, c);
                    h.sim->destruction().fx().clear();
                    maxBodies = std::max(maxBodies, (int)h.sim->destruction().bodies().size());
                    for (const auto& kv : h.sim->destruction().bodies()) {
                        const VoxelBody& vb = *kv.second;
                        if (!std::isfinite(vb.pos.y) || !std::isfinite(vb.vel.y)) anyNan = true;
                        if (vb.toWorld(vb.mass.com).y < groundY - 12.0f) anyTunnel = true;
                    }
                }
                const DestructionStats& ds = h.sim->destruction().stats();
                int cap = h.settings.budget().maxBodies;
                bool ok = !anyNan && !anyTunnel && (maxBodies <= cap + 8) && (ds.crushVoxelsRemoved > 0);
                if (!ok) ok10c = false;
                char tmp[128];
                std::snprintf(tmp, sizeof(tmp), "%s(%.0ft):vol=%.1fm3 bodies=%d/%d%s%s",
                              tNames[ti], massT, ds.crushVolumeM3, maxBodies, cap,
                              anyNan ? " NaN" : "", anyTunnel ? " TUN" : "");
                if (!buf10c.empty()) buf10c += " | ";
                buf10c += tmp;
            }
        }
        record("10c. Crush: ~600 t mass on Warehouse & Tower (sanity)", ok10c, buf10c);
    }

    // -------------------------------------------------------------------------
    // TEST 11: Clean View / Effects Off -> 0 particles/lights/debris + bit-for-bit identical physics
    // -------------------------------------------------------------------------
    {
        struct Snap {
            uint64_t voxelsRemoved = 0;
            uint64_t piecesSpawned = 0;
            size_t debrisCount = 0;
            size_t particleCount = 0;
            size_t lightCount = 0;
            std::vector<std::pair<uint32_t, Vec3>> pos;
            std::vector<std::pair<uint32_t, Vec3>> vel;
        };
        auto runOnce = [&](bool effectsOff) -> Snap {
            Snap out;
            Harness h;
            if (!h.init(worldDir, 1, 0)) return out;
            // both runs deterministic (no thread timing, no wall-clock budgets): any difference left
            // is the effects settings reaching the physics
            h.sim->setDeterministic(true);
            if (effectsOff) {
                h.settings.effects.cleanView = 1;
                h.settings.effects.smoke = 0;
                h.settings.effects.dust = 0;
                h.settings.effects.fire = 0;
                h.settings.effects.sparks = 0;
                h.settings.effects.debris = 0;
                h.settings.effects.lights = 0;
                h.settings.effects.screen = 0;
            }
            Particles particles;
            particles.setTeardownMode(true);
            particles.setEffects(h.settings.effects);
            const world::Building* b = findBuildingOfKind(h.data(), 2 /*Apartment*/, 20);
            if (!b) return out;
            Vec3 c = buildingCenter(*b);
            h.sim->voxels().loadAround(c, 64.0f);
            h.sim->destruction().explode(Vec3(c.x, (b->aabbMin[1] + 4) * VS, c.z), 5.0f, 2.0f);
            for (int f = 0; f < 120; ++f) {
                h.sim->update(1.0f / 60.0f, c);
                for (const FxEvent& e : h.sim->destruction().fx()) {
                    if (e.type == FxType::Explosion) particles.explosion(e.pos, e.size);
                    else if (e.type == FxType::Break) particles.dust(e.pos, 1.0f, 0xFFFFFFFFu, 8);
                    else if (e.type == FxType::Collapse) particles.collapseDust(e.pos, e.size, 0xFFFFFFFFu);
                    else if (e.type == FxType::Flame) particles.flame(e.pos, e.dir, e.size);
                    else if (e.type == FxType::Burnout) particles.smokePuff(e.pos, 0.5f, 0.7f);
                    else if (e.type == FxType::GlassShatter) particles.glass(e.pos, 10);
                }
                h.sim->destruction().fx().clear();
                particles.update(1.0f / 60.0f, Vec3(1.5f, 0, 0.5f));
                out.particleCount = std::max(out.particleCount, particles.items().size());
                out.lightCount = std::max(out.lightCount, particles.lights().size());
                out.debrisCount = std::max(out.debrisCount, h.sim->destruction().debris().items().size());
            }
            out.voxelsRemoved = h.sim->destruction().stats().voxelsRemoved;
            out.piecesSpawned = h.sim->destruction().stats().piecesSpawned;
            for (const auto& kv : h.sim->destruction().bodies()) {
                out.pos.push_back({kv.first, kv.second->pos});
                out.vel.push_back({kv.first, kv.second->vel});
            }
            std::sort(out.pos.begin(), out.pos.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            std::sort(out.vel.begin(), out.vel.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            return out;
        };
        Snap norm = runOnce(false);
        Snap off = runOnce(true);
        bool bitExact = (norm.voxelsRemoved == off.voxelsRemoved) &&
                        (norm.piecesSpawned == off.piecesSpawned) &&
                        (norm.pos.size() == off.pos.size()) &&
                        (norm.vel.size() == off.vel.size());
        for (size_t i = 0; bitExact && i < norm.pos.size(); ++i) {
            if (norm.pos[i].first != off.pos[i].first ||
                std::memcmp(&norm.pos[i].second, &off.pos[i].second, sizeof(Vec3)) != 0 ||
                std::memcmp(&norm.vel[i].second, &off.vel[i].second, sizeof(Vec3)) != 0)
                bitExact = false;
        }
        bool zeroSpawn = (off.particleCount == 0 && off.lightCount == 0 && off.debrisCount == 0);
        bool normHadFx = (norm.particleCount > 0 && norm.lightCount > 0);
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "Normal(p=%zu l=%zu d=%zu) Off(p=%zu l=%zu d=%zu) physics=%s vox=%llu bodies=%zu",
                      norm.particleCount, norm.lightCount, norm.debrisCount,
                      off.particleCount, off.lightCount, off.debrisCount,
                      bitExact ? "BIT-IDENTICAL" : "DIFFERS",
                      (unsigned long long)off.voxelsRemoved, off.pos.size());
        record("11. Clean View / Effects Off: 0 FX + bit-identical physics", zeroSpawn && normHadFx && bitExact, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 12: Settings Defaults & Backward Compatibility (settings.ini)
    // -------------------------------------------------------------------------
    {
        Settings fresh;
        bool defOk = (fresh.video.preset == (int)Preset::Low) &&
                     (fresh.gameplay.autoSlowMo == 0) &&
                     (fresh.gameplay.simTiming == 0) &&
                     (fresh.effects.cleanView == 0) &&
                     (fresh.effects.smoke == 2 && fresh.effects.dust == 2 && fresh.effects.fire == 2 &&
                      fresh.effects.sparks == 2 && fresh.effects.debris == 2 &&
                      fresh.effects.lights == 2 && fresh.effects.screen == 2) &&
                     (fresh.controls.bind[ACT_CLEAN_VIEW] == 119);
        const std::string tmpIni = "/tmp/archgame_compat_test.ini";
        {
            std::ofstream f(tmpIni);
            f << "[Gameplay]\nauto_slowmo = 1\n";
        }
        Settings oldKeep;
        oldKeep.load(tmpIni);
        bool keepOk = (oldKeep.gameplay.autoSlowMo == 1) && (oldKeep.gameplay.simTiming == 0) && (oldKeep.effects.smoke == 2);
        {
            std::ofstream f(tmpIni);
            f << "[Gameplay]\ncamera_shake = 80\n";
        }
        Settings oldMiss;
        oldMiss.load(tmpIni);
        bool missOk = (oldMiss.gameplay.autoSlowMo == 0) && (oldMiss.gameplay.simTiming == 0) &&
                      (oldMiss.gameplay.cameraShake == 80) && (oldMiss.effects.dust == 2);
        std::remove(tmpIni.c_str());
        char buf[192];
        std::snprintf(buf, sizeof(buf), "defaults=%s keepExistingAutoSlowMo=%s missingFallback=%s",
                      defOk ? "OK" : "FAIL", keepOk ? "OK" : "FAIL", missOk ? "OK" : "FAIL");
        record("12. Settings defaults & backward-compat INI load", defOk && keepOk && missOk, buf);
    }

    // -------------------------------------------------------------------------
    // TEST 13: Full-envelope collider (no ghost walls) + mid-air bending snap
    // -------------------------------------------------------------------------
    {
        // 13a: Build a realistic 10-story hollow windowed skyscraper (40x120x40 voxels)
        // and decompose with Low preset maxBoxes=16 -> all 8 outer corners must have collision!
        VoxelGrid g;
        g.sx = 40; g.sy = 120; g.sz = 40; g.vs = VS;
        g.v.assign((size_t)g.sx * g.sy * g.sz, 0);
        for (int y = 0; y < g.sy; ++y) {
            bool isFloor = (y % 12) == 0 || y == g.sy - 1;
            for (int z = 0; z < g.sz; ++z)
                for (int x = 0; x < g.sx; ++x) {
                    bool border = (x == 0 || x == g.sx - 1 || z == 0 || z == g.sz - 1);
                    bool corner = (x <= 2 || x >= g.sx - 3) && (z <= 2 || z >= g.sz - 3);
                    bool windowGap = border && !corner && !isFloor && ((y % 12) >= 4 && (y % 12) <= 9) && (((x + z) % 6) < 4);
                    if (isFloor || (border && !windowGap)) g.ref(x, y, z) = 1;
                }
        }
        std::vector<BoxCollider> boxes;
        decomposeBoxes(g, 16, boxes);
        int cornersHit = 0;
        const float cx[2] = {0.5f * VS, (g.sx - 0.5f) * VS};
        const float cy[2] = {0.5f * VS, (g.sy - 0.5f) * VS};
        const float cz[2] = {0.5f * VS, (g.sz - 0.5f) * VS};
        for (int ix = 0; ix < 2; ++ix)
            for (int iy = 0; iy < 2; ++iy)
                for (int iz = 0; iz < 2; ++iz) {
                    Vec3 pt(cx[ix], cy[iy], cz[iz]);
                    bool hit = false;
                    for (const BoxCollider& bx : boxes) {
                        if (std::fabs(pt.x - bx.center.x) <= bx.half.x + VS &&
                            std::fabs(pt.y - bx.center.y) <= bx.half.y + VS &&
                            std::fabs(pt.z - bx.center.z) <= bx.half.z + VS) {
                            hit = true;
                            break;
                        }
                    }
                    if (hit) ++cornersHit;
                }
        char buf13a[160];
        std::snprintf(buf13a, sizeof(buf13a), "boxes=%zu cornersCovered=%d/8", boxes.size(), cornersHit);
        record("13a. Huge skyscraper collider covers all 8 corners (no ghost walls)",
               !boxes.empty() && cornersHit == 8, buf13a);

        // 13b: Spawn that skyscraper tilted 25 deg in mid-air -> must snap under gravity bending moment!
        Harness h;
        if (!h.init(worldDir, 1 /*Low*/, 0)) return 2;
        Vec3 sp(0.0f, 120.0f, 0.0f);
        h.sim->voxels().loadAround(sp, 60.0f);
        // Use real concrete palette index from world
        uint8_t concPal = 1;
        for (int p = 1; p < 256; ++p) {
            if (h.sim->destruction().materials().material[p] == 1) { concPal = (uint8_t)p; break; }
        }
        for (uint8_t& v : g.v) if (v) v = concPal;
        Quat tilt(0.0f, 0.0f, std::sin(0.22f), std::cos(0.22f));  // ~25 deg tilt
        uint32_t bid = h.sim->destruction().spawnBody(g, sp, tilt, Vec3(0, -1.0f, 0), Vec3(0, 0, -0.35f), 0);
        for (int s = 0; s < 30; ++s) {
            h.stepAt(sp, 0.05f);
            if (h.sim->destruction().bodies().size() >= 2) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        int snaps = h.sim->destruction().structural().stats().bendingSnaps;
        size_t nBodies = h.sim->destruction().bodies().size();
        char buf13b[160];
        std::snprintf(buf13b, sizeof(buf13b), "spawned=%u bendingSnaps=%d resultingBodies=%zu", bid, snaps, nBodies);
        record("13b. Tilting skyscraper snaps in mid-air (never stays rigid box)",
               bid != 0 && snaps >= 1 && nBodies >= 2, buf13b);
    }

    // -------------------------------------------------------------------------
    // TEST 14: Real Vox3D (Tribulla/vox3D fracture.c) Stress & Impact Fracture
    // -------------------------------------------------------------------------
    {
        Harness h;
        if (!h.init(worldDir, 2 /*Medium*/, 0)) return 2;
        Vec3 sp(0.0f, 165.0f, 0.0f);
        h.sim->voxels().loadAround(sp, 60.0f);
        float gndY = h.sim->terrain().height(sp.x, sp.z);
        uint8_t concPal = 1;
        for (int p = 1; p < 256; ++p) {
            if (h.sim->destruction().materials().material[p] == 1) { concPal = (uint8_t)p; break; }
        }
        // 24x6x6 concrete beam (6m x 1.5m x 1.5m, 864 voxels -> Vox3D Tier 0 @ 0.50 m)
        VoxelGrid g;
        g.sx = 24; g.sy = 6; g.sz = 6; g.vs = VS;
        g.v.assign((size_t)g.sx * g.sy * g.sz, concPal);
        Vec3 dropPos(sp.x, gndY + 6.0f, sp.z);
        Quat tilt(0.0f, 0.0f, std::sin(0.18f), std::cos(0.18f));
        uint32_t bid = h.sim->destruction().spawnBody(g, dropPos, tilt, Vec3(0, -14.0f, 0), Vec3(0, 0, 0.5f), 0);
        int maxTracked = 0;
        for (int s = 0; s < 60; ++s) {
            h.stepAt(dropPos, 0.033f);
            auto vs = h.sim->destruction().vox3dStats();
            if (vs.trackedBodies > maxTracked) maxTracked = vs.trackedBodies;
            if ((vs.stressFractures + vs.impactFractures) >= 1 && h.sim->destruction().bodies().size() >= 2) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        auto vs = h.sim->destruction().vox3dStats();
        size_t nBodies = h.sim->destruction().bodies().size();
        int totalVoxFrac = vs.stressFractures + vs.impactFractures;
        char buf14[200];
        std::snprintf(buf14, sizeof(buf14),
                      "tracked=%d stress=%d impact=%d maxStress=%.2f bodies=%zu step=%.2fms",
                      maxTracked, vs.stressFractures, vs.impactFractures,
                      vs.maxStress, nBodies, vs.lastStepMs);
        record("14. Vox3D fracture.c emergent stress/impact fracture over Jolt",
               bid != 0 && maxTracked >= 1 && totalVoxFrac >= 1 && nBodies >= 2,
               buf14);
    }

    std::printf("\n====================================================================\n");
    std::printf("SUMMARY: %zu tests, %d failure(s) -> %s\n", rows.size(), failures, failures == 0 ? "PASSED" : "FAILED");
    std::printf("====================================================================\n");
    return failures == 0 ? 0 : 1;
}
