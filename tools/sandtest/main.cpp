// Headless checks for the deformable sand: print depth and rims, volume balance, slumping,
// tyre ruts with berms, and that tracks survive a save / reload (permanence).
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "game/SandField.h"
#include "world/WorldData.h"

using namespace ag;

static int fails = 0;
static void check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++fails;
}

int main() {
    std::filesystem::remove_all("sandtest_save");
    world::Terrain T;
    T.n = 64;
    T.spacing = 2.0f;
    T.originX = -64;
    T.originZ = -64;
    T.heightScale = 0.01f;
    T.heightOffset = -64;
    T.seaLevel = 0;
    T.heights.assign((size_t)T.n * T.n, (uint16_t)((3.0f + 64) / 0.01f));   // dry beach 3 m above the sea
    T.surface.assign((size_t)T.n * T.n, world::SURF_SAND);
    for (int z = 0; z < T.n; ++z)   // a wet strip near x = 40 m: 0.4 m above the sea
        for (int x = 52; x < T.n; ++x) T.heights[(size_t)z * T.n + x] = (uint16_t)((0.4f + 64) / 0.01f);

    SandField S;
    S.init("sandtest_save", &T);
    std::printf("footprints (walking, dry sand)\n");
    S.footprint(1.0f, 1.0f, 0, -1, true, 80, 1.4f, 0);
    float heel = S.offset(1.0f - 0.095f, 1.0f + 0.075f), toe = S.offset(1.0f - 0.095f, 1.0f - 0.05f);
    float rimMax = 0, sum = 0, minH = 0;
    for (float z = 0.6f; z < 1.4f; z += 0.01f)
        for (float x = 0.6f; x < 1.4f; x += 0.01f) {
            float h = S.offset(x, z);
            rimMax = std::max(rimMax, h);
            minH = std::min(minH, h);
            sum += h * 0.0001f;
        }
    std::printf("    heel %.1f mm, toe %.1f mm, deepest %.1f mm, rim %.1f mm, net volume %.2f L\n", heel * 1000, toe * 1000,
                minH * 1000, rimMax * 1000, sum * 1000);
    check(heel < -0.015f && toe < -0.01f, "print is 1.5-4 cm deep");
    check(rimMax > 0.002f, "displaced sand forms a raised rim");
    check(sum < 0 && sum > -0.0025f, "volume: rim holds most of what was pressed out (rest is compaction)");

    std::printf("wet sand is firmer\n");
    S.footprint(41.0f, 1.0f, 0, -1, true, 80, 1.4f, 0);
    float wetHeel = S.offset(41.0f - 0.095f, 1.075f);
    std::printf("    wet heel %.1f mm vs dry %.1f mm\n", wetHeel * 1000, heel * 1000);
    check(wetHeel > heel * 0.6f && wetHeel < -0.003f, "wet print is shallower");

    std::printf("repeated steps do not dig a hole\n");
    for (int i = 0; i < 20; ++i) S.footprint(1.0f, 1.0f, 0, -1, true, 80, 1.4f, 0);
    float heel20 = S.offset(1.0f - 0.095f, 1.075f);
    std::printf("    heel after 21 steps %.1f mm\n", heel20 * 1000);
    check(heel20 > -0.06f, "depth saturates");

    std::printf("tyre rut (Humvee wheel ~6 kN) with berms, then a 100 kN aircraft wheel\n");
    for (int i = 0; i < 40; ++i) S.tire(10.0f, 5.0f + i * 0.25f, 10.0f, 5.25f + i * 0.25f, 0.32f, 6000, 0, 1);
    float rut = S.offset(10.0f, 10.0f), berm = 0;
    for (float x = 10.1f; x < 10.6f; x += 0.01f) berm = std::max(berm, S.offset(x, 10.0f));
    std::printf("    rut %.1f mm, berm %.1f mm\n", rut * 1000, berm * 1000);
    check(rut < -0.008f && berm > 0.002f, "rut with side berms");
    for (int i = 0; i < 40; ++i) S.tire(20.0f, 5.0f + i * 0.25f, 20.0f, 5.25f + i * 0.25f, 0.45f, 100000, 0, 1);
    float rut2 = S.offset(20.0f, 10.0f);
    std::printf("    aircraft rut %.1f mm\n", rut2 * 1000);
    check(rut2 < rut, "heavier wheel digs deeper");

    std::printf("slumping keeps walls at the angle of repose\n");
    S.crater(30.0f, 20.0f, 1.0f, 0.6f);
    float maxSlope = 0;
    for (float x = 28.5f; x < 31.5f; x += 0.05f) {
        float a = S.offset(x, 20.0f), b = S.offset(x + 0.05f, 20.0f);
        maxSlope = std::max(maxSlope, std::fabs(b - a) / 0.05f);
    }
    std::printf("    steepest wall %.0f deg\n", std::atan(maxSlope) * 57.3f);
    check(std::atan(maxSlope) * 57.3f < 45.0f, "dry sand walls below ~40 deg");

    std::printf("permanence: save, reload in a fresh field\n");
    S.saveAll();
    {
        SandField R;
        R.init("sandtest_save", &T);
        float h = R.offset(1.0f - 0.095f, 1.075f);
        std::printf("    reloaded heel %.1f mm (was %.1f), %d tiles, %.1f KB on disk\n", h * 1000, heel20 * 1000, R.savedTiles(),
                    R.savedBytes() / 1024.0);
        check(std::fabs(h - heel20) < 0.0011f, "tracks survive save / reload");
    }
    std::printf("erosion (optional) washes the swash zone\n");
    float before = S.offset(41.0f - 0.095f, 1.075f);
    for (int i = 0; i < 600; ++i) S.update(Vec3(40, 0, 1), 0.5f, i * 0.5, true);
    float after = S.offset(41.0f - 0.095f, 1.075f);
    std::printf("    wet print %.1f mm -> %.1f mm after 5 min of waves\n", before * 1000, after * 1000);
    check(std::fabs(after) < std::fabs(before) * 0.5f, "waves soften tracks when Sand Erosion is on");
    std::filesystem::remove_all("sandtest_save");
    std::printf(fails ? "FAILED (%d)\n" : "PASSED\n", fails);
    return fails ? 1 : 0;
}
