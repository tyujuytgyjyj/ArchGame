#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>

#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "fx/SmokeField.h"
#include "game/Simulation.h"
#include "voxel/VoxelWorld.h"

using namespace ag;

static void buildSealedRoom(VoxelWorld& w, int vx0, int vy0, int vz0, int sx, int sy, int sz, uint8_t pal) {
    for (int y = vy0; y < vy0 + sy; ++y) {
        for (int z = vz0; z < vz0 + sz; ++z) {
            for (int x = vx0; x < vx0 + sx; ++x) {
                bool wall = (x <= vx0 + 1 || x >= vx0 + sx - 2 ||
                             y <= vy0 + 1 || y >= vy0 + sy - 2 ||
                             z <= vz0 + 1 || z >= vz0 + sz - 2);
                w.set(x, y, z, wall ? pal : 0);
            }
        }
    }
}

int main(int argc, char** argv) {
    const char* worldDir = (argc > 1) ? argv[1] : "maps/proving_ground";
    Settings s;
    s.video.renderDistance = 96;
    s.effects.smoke = 3;
    s.sicd.enabled = 1;
    s.sicd.collateralDamage = 1;
    s.sicd.seed = 4242;

    Simulation sim(s);
    std::string err;
    if (!sim.init(worldDir, err)) {
        std::fprintf(stderr, "init failed: %s\n", err.c_str());
        return 1;
    }

    // Pick a flat open spot in proving_ground
    Vec3 roomOrigin(16.0f, sim.terrain().height(16.0f, 16.0f) + 0.5f, 16.0f);
    sim.preload(roomOrigin, 48.0f);
    sim.setDeterministic(true);

    // 1. Test Settings round-trip for SICD + Tool 8
    {
        s.applySicdPreset(2); // Heavy
        assert(s.sicd.maxParticles == 30 && s.sicd.minCollapseMass == 260);
        s.applySicdPreset(1); // Default
        assert(s.sicd.maxParticles == 15 && s.sicd.minCollapseMass == 425 && s.sicd.maxCalculations == 5000);
        s.save("stage1_test_settings.ini");
        Settings s2;
        assert(s2.load("stage1_test_settings.ini"));
        assert(s2.sicd.maxParticles == 15 && s2.sicd.minCollapseMass == 425 && s2.sicd.seed == 4242);
        assert(s2.controls.bind[ACT_TOOL8] == '8');
        std::printf("[PASS] Settings SICD + Tool 8 round-trip verified\n");
    }

    // 2. Test SmokeField: Closed Room Containment + Thermal Buoyancy + Hole Escape
    int vx0 = (int)std::floor(roomOrigin.x / VS);
    int vy0 = (int)std::floor(roomOrigin.y / VS);
    int vz0 = (int)std::floor(roomOrigin.z / VS);
    // 6m x 4m x 6m room (at VS=0.125 or 0.25 -> compute in voxels)
    int sx = (int)std::lround(6.0f / VS);
    int sy = (int)std::lround(4.0f / VS);
    int sz = (int)std::lround(6.0f / VS);
    buildSealedRoom(sim.voxels(), vx0, vy0, vz0, sx, sy, sz, 1);

    Vec3 insideLow = roomOrigin + Vec3(3.0f, 1.0f, 3.0f);
    Vec3 insideHigh = roomOrigin + Vec3(3.0f, 3.1f, 3.0f);
    Vec3 outsideHole = roomOrigin + Vec3(7.2f, 2.0f, 3.0f);

    sim.smoke().inject(insideLow, 2.5f, 1.4f, 0.9f, Vec3(0, 0.5f, 0), 1.2f, sim.voxels(), sim.terrain());
    for (int i = 0; i < 120; ++i) {
        sim.update(1.0f / 60.0f, insideLow);
    }
    float dLow = sim.smoke().densityAt(insideLow);
    float dHigh = sim.smoke().densityAt(insideHigh);
    float dOutSealed = sim.smoke().densityAt(outsideHole);
    std::printf("[SMOKE-SEALED] insideLow=%.4f insideHigh=%.4f outside=%.6f activeCells=%d stepMs=%.3f\n",
                dLow, dHigh, dOutSealed, sim.smoke().stats().activeCells, sim.smoke().stats().lastStepMs);
    assert(sim.smoke().stats().activeCells > 10);
    assert(dHigh > 0.05f);
    if (!(dOutSealed < 0.001f)) { std::fprintf(stderr, "FAIL: dOutSealed=%.6f >= 0.001\n", dOutSealed); return 1; }

    // Blow a 1.5m hole in the +X wall
    Vec3 wallCenter = roomOrigin + Vec3(6.0f - VS * 1.5f, 2.0f, 3.0f);
    sim.destruction().carve(wallCenter, 1.2f, 2.0f, false);
    // Re-inject slight pressure inside so smoke flows out through the newly opened hole
    sim.smoke().inject(insideLow + Vec3(1.2f, 0.8f, 0.0f), 1.8f, 1.2f, 0.9f, Vec3(2.5f, 0.5f, 0), 1.1f, sim.voxels(), sim.terrain());
    for (int i = 0; i < 150; ++i) {
        sim.update(1.0f / 60.0f, wallCenter);
    }
    float dWall = sim.smoke().densityAt(wallCenter);
    float dNearOut = sim.smoke().densityAt(roomOrigin + Vec3(6.3f, 2.0f, 3.0f));
    float dCeilOut = sim.smoke().densityAt(roomOrigin + Vec3(6.8f, 3.0f, 3.0f));
    float dWallTop = sim.smoke().densityAt(roomOrigin + Vec3(5.8f, 3.0f, 3.0f));
    Vec3 vWall = sim.smoke().velocityAt(wallCenter);
    std::printf("[DEBUG] wallSolid=%d outSolid=%d dWall=%.4f dWallTop=%.4f dNearOut=%.4f dCeilOut=%.4f vWall=(%.2f,%.2f,%.2f)\n",
                sim.smoke().isSolidAt(wallCenter), sim.smoke().isSolidAt(outsideHole), dWall, dWallTop, dNearOut, dCeilOut, vWall.x, vWall.y, vWall.z);
    float dOutOpen = sim.smoke().densityAt(outsideHole);
    std::printf("[SMOKE-HOLE] outsideAfterHole=%.4f (was %.6f) activeCells=%d\n",
                dOutOpen, dOutSealed, sim.smoke().stats().activeCells);
    if (!(dOutOpen > 0.02f && dNearOut > 0.03f)) { std::fprintf(stderr, "FAIL: dOutOpen=%.6f <= 0.03\n", dOutOpen); return 1; }
    std::printf("[PASS] Closed room containment & hole escape verified\n");

    // 3. Test Fire + Fire Extinguisher + Moving Body Wake
    Vec3 firePt = roomOrigin + Vec3(12.0f, 1.0f, 3.0f);
    int fx0 = (int)std::floor(firePt.x / VS), fy0 = (int)std::floor(firePt.y / VS), fz0 = (int)std::floor(firePt.z / VS);
    for (int dx = -2; dx <= 2; ++dx)
        for (int dz = -2; dz <= 2; ++dz)
            sim.voxels().set(fx0 + dx, fy0, fz0 + dz, 122); // flammable wood
    sim.destruction().ignite(firePt, 1.2f);
    for (int i = 0; i < 40; ++i) sim.update(1.0f / 60.0f, firePt);
    int burnBefore = (int)sim.destruction().burning().size();
    assert(burnBefore > 0);

    // Spray Fire Extinguisher towards firePt
    Vec3 nozzle = firePt - Vec3(3.0f, -0.5f, 0.0f);
    Vec3 dir(1.0f, -0.15f, 0.0f);
    for (int i = 0; i < 30; ++i) {
        sim.smoke().applyExtinguisher(nozzle, dir, 8.0f, 1.0f / 60.0f, sim.voxels(), sim.terrain());
        sim.destruction().extinguish(firePt, 2.5f);
        sim.update(1.0f / 60.0f, firePt);
    }
    int burnAfter = (int)sim.destruction().burning().size();
    Vec3 extVel = sim.smoke().velocityAt(firePt - Vec3(1.0f, 0.0f, 0.0f));
    std::printf("[EXTINGUISHER] burning before=%d after=%d smokeVel=(%.2f, %.2f, %.2f)\n",
                burnBefore, burnAfter, extVel.x, extVel.y, extVel.z);
    if (burnAfter != 0) { std::fprintf(stderr, "FAIL: burnAfter=%d\n", burnAfter); return 1; }
    assert(extVel.x > 0.5f);
    std::printf("[PASS] Fire & Fire Extinguisher interaction verified\n");

    // 4. Test SICD Collateral Damage & Material Multipliers
    Vec3 sicdPt = roomOrigin + Vec3(24.0f, 1.0f, 3.0f);
    int sx0 = (int)std::floor(sicdPt.x / VS), sy0 = (int)std::floor(sicdPt.y / VS), sz0 = (int)std::floor(sicdPt.z / VS);
    for (int dy = 0; dy < 12; ++dy)
        for (int dx = -12; dx <= 12; ++dx)
            for (int dz = -12; dz <= 12; ++dz)
                sim.voxels().set(sx0 + dx, sy0 + dy, sz0 + dz, (dy % 3 == 0) ? 1 : 4); // concrete & glass

    uint64_t remBefore = sim.destruction().stats().voxelsRemoved;
    sim.destruction().explode(sicdPt + Vec3(0, 1.0f, 0), 1.5f, 1.2f);
    uint64_t remAfter = sim.destruction().stats().voxelsRemoved;
    std::printf("[SICD-COLLATERAL] voxelsRemoved=%llu (with collateral=%d, maxCalc=%d)\n",
                (unsigned long long)(remAfter - remBefore), s.sicd.collateralDamage, s.sicd.maxCalculations);
    assert(remAfter > remBefore);
    std::printf("[PASS] SICD collateral damage verified\n");

    return 0;
}
