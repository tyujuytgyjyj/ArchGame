// Headless shallow-water physics test (karhu/terrain-erosion MIT solver over ArchGame).
// Tests:
//   1. Rain crater pooling: light rain vs heavy storm fills a crater proportionally.
//   2. Coastal wave beach crater flooding: wave washes into beach crater & stays pooled after receding.
//   3. Coastal surge / tsunami destroys beach house voxels via hydrodynamic pressure + builds render mesh.
//   4. Performance budget: 128x128 shallow-water solver runs smoothly in real time on CPU.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "core/Log.h"
#include "core/Settings.h"
#include "game/Simulation.h"
#include "game/WaterSim.h"

using namespace ag;

static bool check(bool cond, const char* msg, int& fails) {
    if (cond) {
        std::printf("  PASS: %s\n", msg);
        return true;
    }
    std::printf("  FAIL: %s\n", msg);
    ++fails;
    return false;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: watertest <worldDir>\n");
        return 2;
    }
    const std::string worldDir = argv[1];
    logInit("watertest.log");

    Settings set;
    set.applyPreset(Preset::Low);

    int fails = 0;

    // ------------------------------------------------------------------
    // Test 1: Rain fills a bomb crater proportionally (Heavy > Light > 0)
    // ------------------------------------------------------------------
    std::printf("\n[Test 1] Rain crater pooling (Light vs Heavy storm)\n");
    {
        auto simLight = std::make_unique<ag::Simulation>(set);
        auto simHeavy = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!simLight->init(worldDir, err) || !simHeavy->init(worldDir, err)) {
            std::printf("  FAIL: Simulation::init failed: %s\n", err.c_str());
            return 1;
        }

        // Find an inland point well above sea level
        const float sea = simLight->data().terrain.seaLevel;
        Vec3 inland(0, 0, 0);
        bool foundInland = false;
        for (float z = -1200; z <= 1200 && !foundInland; z += 40.0f) {
            for (float x = -1200; x <= 1200 && !foundInland; x += 40.0f) {
                float h = simLight->terrain().height(x, z);
                if (h > sea + 6.0f && h < sea + 30.0f) {
                    inland = Vec3(x, h, z);
                    foundInland = true;
                }
            }
        }
        check(foundInland, "found inland test site above sea level", fails);

        // Carve an identical 6m-radius, 3m-deep crater in both simulations
        simLight->terrain().crater(inland, 6.0f, 3.0f);
        simHeavy->terrain().crater(inland, 6.0f, 3.0f);
        simLight->preload(inland, 64.0f);
        simHeavy->preload(inland, 64.0f);

        simLight->waterSim().setRainIntensity(0.30f);   // light rain
        simHeavy->waterSim().setRainIntensity(1.0f);   // heavy storm

        const float dt = 1.0f / 30.0f;
        for (int i = 0; i < 180; ++i) {   // 6 seconds of rain
            simLight->update(dt, inland);
            simHeavy->update(dt, inland);
        }

        float depthLight = simLight->waterSim().depthAt(inland.x, inland.z);
        float depthHeavy = simHeavy->waterSim().depthAt(inland.x, inland.z);
        float rimHeavy   = simHeavy->waterSim().depthAt(inland.x + 12.0f, inland.z);

        std::printf("  inland=(%.1f, %.1f), crater depth light=%.4fm, heavy=%.4fm, rim=%.4fm\n",
                    inland.x, inland.z, depthLight, depthHeavy, rimHeavy);

        check(depthLight > 0.02f, "light rain accumulates measurable water in crater", fails);
        check(depthHeavy > depthLight * 1.8f, "heavy storm fills crater significantly deeper than light rain", fails);
        check(depthHeavy > rimHeavy * 1.15f, "water pools deeper inside crater pit than on surrounding rim", fails);
    }

    // ------------------------------------------------------------------
    // Test 2: Coastal wave washes onto beach, flows into beach crater,
    //         and stays pooled inside the crater after the wave recedes
    // ------------------------------------------------------------------
    std::printf("\n[Test 2] Beach crater flooding & pooling after sea wave recedes\n");
    {
        auto sim = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!sim->init(worldDir, err)) {
            std::printf("  FAIL: Simulation::init failed: %s\n", err.c_str());
            return 1;
        }
        const float sea = sim->data().terrain.seaLevel;

        // Locate a shoreline beach point just above sea level (sea + 0.6..2.2m) adjacent to ocean
        Vec3 beach(0, 0, 0);
        Vec3 inlandDir(0, 0, 1);
        bool foundBeach = false;
        for (float z = -2000; z <= 2000 && !foundBeach; z += 16.0f) {
            for (float x = -2000; x <= 2000 && !foundBeach; x += 16.0f) {
                float h = sim->terrain().height(x, z);
                if (h >= sea + 1.0f && h <= sea + 2.5f) {
                    // Verify gentle sandy beach (all 4 neighbors 6m away within +-0.8m of h)
                    bool gentle = true;
                    const float dx[4] = {1, -1, 0, 0};
                    const float dz[4] = {0, 0, 1, -1};
                    for (int k = 0; k < 4; ++k) {
                        float hn = sim->terrain().height(x + dx[k] * 6.0f, z + dz[k] * 6.0f);
                        if (std::fabs(hn - h) > 0.8f) { gentle = false; break; }
                    }
                    if (!gentle) continue;
                    // Check if ocean is within 40m in one of the 4 cardinal directions
                    for (int k = 0; k < 4; ++k) {
                        float hSea = sim->terrain().height(x - dx[k] * 40.0f, z - dz[k] * 40.0f);
                        if (hSea < sea - 0.3f) {
                            beach = Vec3(x, h, z);
                            inlandDir = Vec3(dx[k], 0, dz[k]);
                            foundBeach = true;
                            break;
                        }
                    }
                }
            }
        }
        check(foundBeach, "found coastal beach slope adjacent to ocean", fails);

        // Dig a 5m-radius, 2.5m-deep crater in the beach sand
        sim->terrain().crater(beach, 5.0f, 2.5f);
        sim->preload(beach, 64.0f);

        // Trigger a wave pushing inland from the sea across the beach crater
        sim->waterSim().triggerWave(5.5f, 6.0f, Vec2(inlandDir.x, inlandDir.z));

        const float dt = 1.0f / 30.0f;
        float peakDepth = 0.0f;
        for (int i = 0; i < 180; ++i) {   // 6 seconds for wave arrival
            sim->update(dt, beach);
            float d = sim->waterSim().depthAt(beach.x, beach.z);
            if (d > peakDepth) peakDepth = d;
        }
        // Let wave recede for another 4 seconds
        for (int i = 0; i < 120; ++i) {
            sim->update(dt, beach);
        }
        float pooledDepth = sim->waterSim().depthAt(beach.x, beach.z);
        std::printf("  beach=(%.1f, %.1f), peak wave depth=%.3fm, pooled depth after recede=%.3fm\n",
                    beach.x, beach.z, peakDepth, pooledDepth);

        check(peakDepth > 0.25f, "coastal wave reaches and floods beach crater", fails);
        check(pooledDepth > 0.10f, "water remains pooled inside beach crater after wave recedes", fails);
    }

    // ------------------------------------------------------------------
    // Test 3: Strong surge wave / tsunami damages a beachside voxel house
    //         and produces non-empty water render mesh
    // ------------------------------------------------------------------
    std::printf("\n[Test 3] Tsunami hydrodynamic pressure destroys beachside house + render mesh\n");
    {
        auto sim = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!sim->init(worldDir, err)) {
            std::printf("  FAIL: Simulation::init failed: %s\n", err.c_str());
            return 1;
        }
        const float sea = sim->data().terrain.seaLevel;

        // Find coastal beach spot
        Vec3 beach(0, 0, 0);
        Vec3 inlandDir(0, 0, 1);
        bool foundBeach = false;
        for (float z = -2000; z <= 2000 && !foundBeach; z += 16.0f) {
            for (float x = -2000; x <= 2000 && !foundBeach; x += 16.0f) {
                float h = sim->terrain().height(x, z);
                if (h >= sea + 0.5f && h <= sea + 2.0f) {
                    const float dx[4] = {1, -1, 0, 0};
                    const float dz[4] = {0, 0, 1, -1};
                    for (int k = 0; k < 4; ++k) {
                        float hSea = sim->terrain().height(x - dx[k] * 24.0f, z - dz[k] * 24.0f);
                        if (hSea < sea - 0.5f) {
                            beach = Vec3(x, h, z);
                            inlandDir = Vec3(dx[k], 0, dz[k]);
                            foundBeach = true;
                            break;
                        }
                    }
                }
            }
        }
        check(foundBeach, "found beachfront build site", fails);
        sim->preload(beach, 80.0f);

        // Build a 4m x 3m x 4m beach house (brick/wood voxels) right on the beach
        int baseVx = (int)std::floor(beach.x / VS);
        int baseVy = (int)std::floor(beach.y / VS);
        int baseVz = (int)std::floor(beach.z / VS);
        int placed = 0;
        const uint8_t wallMat = 3; // wood/brick building material
        for (int dy = 0; dy < 12; ++dy) {
            for (int dx = -8; dx <= 8; ++dx) {
                for (int dz = -8; dz <= 8; ++dz) {
                    bool isWall = (dx == -8 || dx == 8 || dz == -8 || dz == 8 || dy == 11);
                    if (isWall) {
                        if (sim->voxels().set(baseVx + dx, baseVy + dy, baseVz + dz, wallMat))
                            ++placed;
                    }
                }
            }
        }
        std::printf("  built beachfront house: %d voxels at (%.1f, %.1f, %.1f)\n",
                    placed, beach.x, beach.y, beach.z);
        check(placed > 500, "built beachfront voxel house (>500 voxels)", fails);

        // Launch a powerful 7.0m coastal surge wave / tsunami into the house
        sim->waterSim().triggerWave(7.0f, 6.0f, Vec2(inlandDir.x, inlandDir.z));
        const float dt = 1.0f / 30.0f;
        for (int i = 0; i < 180; ++i) {
            sim->update(dt, beach);
        }

        // Count remaining house voxels
        int remaining = 0;
        for (int dy = 0; dy < 12; ++dy) {
            for (int dx = -8; dx <= 8; ++dx) {
                for (int dz = -8; dz <= 8; ++dz) {
                    bool isWall = (dx == -8 || dx == 8 || dz == -8 || dz == 8 || dy == 11);
                    if (isWall && sim->voxels().get(baseVx + dx, baseVy + dy, baseVz + dz) != 0)
                        ++remaining;
                }
            }
        }
        int destroyed = placed - remaining;
        const WaterSimStats& st = sim->waterSim().stats();

        std::vector<WaterSimVertex> verts;
        std::vector<uint32_t> inds;
        sim->waterSim().buildRenderMesh(verts, inds);

        std::printf("  house voxels destroyed=%d/%d, waterSim carved=%llu, maxSpeed=%.2fm/s, mesh=%zu verts / %zu tris\n",
                    destroyed, placed, (unsigned long long)st.voxelsDamaged, st.maxSpeedMs, verts.size(), inds.size() / 3);

        check(destroyed > 20, "tsunami hydrodynamic pressure damaged/destroyed beachfront house voxels", fails);
        check(verts.size() > 100 && inds.size() > 100, "water render mesh generated non-empty geometry", fails);
    }

    // ------------------------------------------------------------------
    // Test 4: Performance budget (128x128 solver step time)
    // ------------------------------------------------------------------
    std::printf("\n[Test 4] CPU performance budget (128x128 shallow-water grid)\n");
    {
        auto sim = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!sim->init(worldDir, err)) return 1;
        Vec3 center(0, sim->terrain().height(0, 0), 0);
        sim->preload(center, 64.0f);
        sim->waterSim().setRainIntensity(1.0f);

        // Warm up 10 frames
        for (int i = 0; i < 10; ++i) sim->update(1.0f / 30.0f, center);

        double t0 = nowSeconds();
        const int frames = 60;
        float sumWaterMs = 0.0f;
        for (int i = 0; i < frames; ++i) {
            sim->update(1.0f / 30.0f, center);
            sumWaterMs += sim->waterSim().stats().lastStepMs;
        }
        double elapsedMs = (nowSeconds() - t0) * 1000.0;
        float avgWaterMs = sumWaterMs / frames;
        std::printf("  60 frames total=%.1fms, avg WaterSim step=%.3fms/frame\n", elapsedMs, avgWaterMs);
        check(avgWaterMs < 12.0f, "WaterSim CPU step stays within real-time budget (<12ms/frame)", fails);
    }


    // ------------------------------------------------------------------
    // Test 5: 4x4 km City-Wide Macro Tsunami (dual-grid)
    // ------------------------------------------------------------------
    std::printf("\n[Test 5] 4x4 km City-Wide Macro Tsunami propagation\n");
    {
        auto sim = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!sim->init(worldDir, err)) return 1;
        Vec3 center(0, sim->terrain().height(0, 0), 0);
        sim->preload(center, 64.0f);
        sim->waterSim().triggerWave(8.5f, 22.0f, Vec2(1.0f, 0.0f));
        for (int i = 0; i < 90; ++i) sim->update(1.0f / 30.0f, center);
        const WaterSimStats& st = sim->waterSim().stats();
        std::vector<WaterSimVertex> verts;
        std::vector<uint32_t> inds;
        sim->waterSim().buildRenderMesh(verts, inds);
        std::printf("  macroActive=%d, macroWetCells=%d, macroMaxDepth=%.2fm, combinedMesh=%zu verts / %zu tris\n",
                    (int)st.macroTsunamiActive, st.macroWetCells, st.macroMaxDepthM, verts.size(), inds.size() / 3);
        check(st.macroTsunamiActive && st.macroWetCells > 500, "4x4 km macro tsunami sweeps across city domain (>500 macro cells)", fails);
        check(st.macroMaxDepthM > 3.0f, "macro tsunami maintains >3m wave wall height", fails);
        check(verts.size() > 500 && inds.size() > 500, "dual-grid tsunami generates smooth ocean-shader mesh", fails);
    }

    // ------------------------------------------------------------------
    // Test 6: 3D VoxelFluid + Water Hose fills concrete tank & drains when breached
    // ------------------------------------------------------------------
    std::printf("\n[Test 6] 3D VoxelFluid Water Hose fills concrete tank & drains out when wall is blown open\n");
    {
        auto sim = std::make_unique<ag::Simulation>(set);
        std::string err;
        if (!sim->init(worldDir, err)) return 1;
        const float sea = sim->data().terrain.seaLevel;
        Vec3 site(0, 0, 0);
        bool found = false;
        for (float z = -1200; z <= 1200 && !found; z += 40.0f) {
            for (float x = -1200; x <= 1200 && !found; x += 40.0f) {
                float h = sim->terrain().height(x, z);
                if (h > sea + 8.0f && h < sea + 30.0f) {
                    site = Vec3(x, h, z);
                    found = true;
                }
            }
        }
        check(found, "found dry inland site for concrete pool/tank", fails);
        sim->preload(site, 64.0f);

        // Build a watertight 5m x 2.5m x 5m hollow concrete tank (walls 2 voxels thick = 0.5m)
        int bx = (int)std::floor(site.x / VS);
        int by = (int)std::floor((site.y + 0.5f) / VS);
        int bz = (int)std::floor(site.z / VS);
        const uint8_t concreteMat = 1;
        for (int dy = 0; dy < 10; ++dy) {
            for (int dz = -10; dz <= 10; ++dz) {
                for (int dx = -10; dx <= 10; ++dx) {
                    bool floorOrWall = (dy <= 1) || (std::abs(dx) >= 9) || (std::abs(dz) >= 9);
                    sim->voxels().set(bx + dx, by + dy, bz + dz, floorOrWall ? concreteMat : 0);
                }
            }
        }

        Vec3 insidePt((bx + 0.5f) * VS, (by + 4.0f) * VS, (bz + 0.5f) * VS);
        Vec3 outsidePt((bx + 14.0f) * VS, (by + 2.0f) * VS, (bz + 0.5f) * VS);

        // Spray Water Hose inside the tank for 3.5 seconds
        const float dt = 1.0f / 30.0f;
        for (int i = 0; i < 105; ++i) {
            sim->waterSim().injectHoseWater(insidePt, 2.2f * dt, sim->voxels(), sim->terrain());
            sim->update(dt, site);
        }
        float depthInBefore = sim->waterSim().voxelFluid().waterDepthAt(insidePt.x, insidePt.z);
        float depthOutBefore = sim->waterSim().voxelFluid().waterDepthAt(outsidePt.x, outsidePt.z);
        std::vector<WaterSimVertex> verts;
        std::vector<uint32_t> inds;
        sim->waterSim().buildRenderMesh(verts, inds);
        std::printf("  after hose fill: insideDepth=%.3fm, outsideDepth=%.3fm, activeCells=%d, step=%.3fms, mesh=%zu verts\n",
                    depthInBefore, depthOutBefore, sim->waterSim().voxelFluid().stats().activeCells,
                    sim->waterSim().voxelFluid().stats().lastStepMs, verts.size());

        check(depthInBefore > 0.45f, "Water Hose fills concrete tank (>0.45m depth inside)", fails);
        check(depthOutBefore < 0.05f, "watertight tank walls keep hose water contained inside", fails);
        check(verts.size() > 20, "3D VoxelFluid generates ocean-shader render mesh", fails);

        // Now blow a breach in the +X wall of the tank!
        for (int dy = 2; dy <= 7; ++dy)
            for (int dz = -3; dz <= 3; ++dz)
                for (int dx = 8; dx <= 11; ++dx)
                    sim->voxels().set(bx + dx, by + dy, bz + dz, 0);

        for (int i = 0; i < 120; ++i) sim->update(dt, site);
        float depthInAfter = sim->waterSim().voxelFluid().waterDepthAt(insidePt.x, insidePt.z);
        float depthOutAfter = sim->waterSim().voxelFluid().waterDepthAt(outsidePt.x, outsidePt.z);
        std::printf("  after wall breach: insideDepth=%.3fm -> %.3fm, outsideDepth=%.3fm -> %.3fm\n",
                    depthInBefore, depthInAfter, depthOutBefore, depthOutAfter);

        check(depthInAfter < depthInBefore * 0.85f && depthOutAfter > 0.03f,
              "breaching tank wall drains water out onto the outside ground", fails);
    }

    std::printf("\n=== watertest: %s (%d failures) ===\n", fails == 0 ? "ALL PASSED" : "FAILED", fails);
    return fails == 0 ? 0 : 1;
}
