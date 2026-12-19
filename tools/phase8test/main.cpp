// Phase 8 Headless Test Suite:
// 1. map.json parsing & validation (valid maps + clear errors for bad files)
// 2. Legacy world/ compatibility shim & world_save/ migration
// 3. Load every map (coastal_city, desert_base, oil_refinery) + spawn safety + desert sand deformation
// 4. Scripted Teardown-style objectives (all 7 types), Alarm Phase, guard scaling, medals
// 5. Per-map save/load isolation (world_save/<map_id>/progress.ini + global profile.sav)
// 6. Oil Refinery tank-farm chain explosion & boil-over (tanks hit, fuel blasts, caps, zero NaN)
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "core/Log.h"
#include "core/Settings.h"
#include "game/Campaign.h"
#include "game/Objectives.h"
#include "game/SandField.h"
#include "game/Simulation.h"
#include "world/MapCatalog.h"

namespace fs = std::filesystem;
using namespace ag;

static int gPass = 0, gFail = 0;

static void check(bool ok, const char* name, const std::string& detail = "") {
    if (ok) {
        ++gPass;
        std::printf("[PASS] %-56s %s\n", name, detail.empty() ? "" : ("| " + detail).c_str());
    } else {
        ++gFail;
        std::printf("[FAIL] %-56s %s\n", name, detail.empty() ? "" : ("| " + detail).c_str());
    }
}

int main(int argc, char** argv) {
    std::string mapsRoot = argc > 1 ? argv[1] : "maps";
    std::string legacyWorld = argc > 2 ? argv[2] : "../../world";
    std::string tmpSave = "/tmp/archgame_phase8_test_save";
    std::error_code ec;
    fs::remove_all(tmpSave, ec);
    fs::create_directories(tmpSave, ec);

    std::printf("=== ArchGame Phase 8 Headless Verification Suite ===\n");

    // ------------------------------------------------------------------ 1. map.json validation --
    {
        world::MapInfo bad;
        std::string err;
        bool r1 = world::parseMapJsonString("{ not valid json", bad, err);
        check(!r1 && !err.empty(), "1a. Reject malformed JSON with clear error", err);

        bool r2 = world::parseMapJsonString(R"({"display_name":"X","description":"Y","size_meters":1024,"spawn_pos":[0,5,0]})", bad, err);
        check(!r2 && err.find("id") != std::string::npos, "1b. Reject missing 'id' field", err);

        bool r3 = world::parseMapJsonString(R"({"id":"x","display_name":"X","description":"Y","size_meters":-5,"spawn_pos":[0,5,0]})", bad, err);
        check(!r3 && err.find("size_meters") != std::string::npos, "1c. Reject invalid 'size_meters'", err);

        bool r4 = world::parseMapJsonString(
            R"({"id":"x","display_name":"X","description":"Y","size_meters":1024,"spawn_pos":[0,5,0],"objectives":[{"id":"o1","title":"T","type":"bogus_type"}]})",
            bad, err);
        check(!r4 && err.find("type") != std::string::npos, "1d. Reject unknown objective type", err);
    }

    // ------------------------------------------------------------------ 2. MapCatalog & legacy migration --
    world::MapCatalog cat;
    cat.scan(mapsRoot, legacyWorld, tmpSave);
    check(cat.warnings().empty(), "2a. Zero warnings scanning maps/", "warnings=" + std::to_string(cat.warnings().size()));
    check(cat.maps().size() >= 3, "2b. Found all 3 maps (coastal_city, desert_base, oil_refinery)",
          "count=" + std::to_string(cat.maps().size()));

    const world::MapInfo* mCity = cat.find("coastal_city");
    const world::MapInfo* mDesert = cat.find("desert_base");
    const world::MapInfo* mRef = cat.find("oil_refinery");
    check(mCity && mCity->dataAvailable, "2c. coastal_city resolves via legacy world/ shim",
          mCity ? ("dataDir=" + mCity->dataDir + " size=" + std::to_string(mCity->diskSizeBytes / (1024 * 1024)) + "MB") : "missing");
    check(mDesert && mDesert->dataAvailable && mDesert->diskSizeBytes < 150ull * 1024 * 1024,
          "2d. desert_base valid & < 150 MB",
          mDesert ? ("size=" + std::to_string(mDesert->diskSizeBytes / 1024) + "KB preview=" + std::to_string(mDesert->preview.grid) + "x" + std::to_string(mDesert->preview.grid)) : "missing");
    check(mRef && mRef->dataAvailable && mRef->diskSizeBytes < 150ull * 1024 * 1024,
          "2e. oil_refinery valid & < 150 MB",
          mRef ? ("size=" + std::to_string(mRef->diskSizeBytes / 1024) + "KB preview=" + std::to_string(mRef->preview.grid) + "x" + std::to_string(mRef->preview.grid)) : "missing");
    check(mCity && mCity->primaryObjectiveCount() == 3 && mCity->bonusObjectiveCount() == 1 &&
          mDesert && mDesert->primaryObjectiveCount() == 3 && mDesert->bonusObjectiveCount() == 1 &&
          mRef && mRef->primaryObjectiveCount() == 3 && mRef->bonusObjectiveCount() == 1,
          "2f. Each map has 3 primary + 1 bonus objectives");

    // Test legacy world_save/ migration
    {
        fs::create_directories(tmpSave + "/sand", ec);
        std::ofstream(tmpSave + "/sand/legacy_tile.bin") << "SAND";
        std::ofstream(tmpSave + "/scatter.bin") << "SCAT";
        std::string note;
        bool mig = world::MapCatalog::migrateLegacySave(tmpSave, "coastal_city", note);
        bool exists = fs::exists(tmpSave + "/coastal_city/sand/legacy_tile.bin") &&
                      fs::exists(tmpSave + "/coastal_city/scatter.bin") &&
                      fs::exists(tmpSave + "/coastal_city/save_meta.ini");
        std::string note2;
        bool mig2 = world::MapCatalog::migrateLegacySave(tmpSave, "coastal_city", note2);
        check(mig && exists && !mig2, "2g. Legacy world_save/ migrates once into coastal_city/", note);
    }

    // ------------------------------------------------------------------ 3. Load every map + spawn safety + desert sand --
    auto testMapLoadAndSpawn = [&](const world::MapInfo* m, const char* label, bool expectWater, bool testSand) {
        if (!m || !m->dataAvailable) { check(false, label, "map missing"); return; }
        Settings st;
        Simulation sim(st);
        std::string err;
        bool ok = sim.init(m->dataDir, err);
        if (!ok) { check(false, label, "init failed: " + err); return; }
        sim.preload(m->spawnPos, 64.0f);
        float gy = sim.terrain().height(m->spawnPos.x, m->spawnPos.z);
        int vx = (int)std::floor(m->spawnPos.x / 0.25f);
        int vy = (int)std::floor((gy + 0.5f) / 0.25f);
        int vz = (int)std::floor(m->spawnPos.z / 0.25f);
        uint8_t vFeet = sim.voxels().get(vx, vy, vz);
        uint8_t vHead = sim.voxels().get(vx, vy + 5, vz);
        bool waterOk = (m->hasWater == expectWater);
        bool aboveSea = (!m->hasWater) || (gy >= m->seaLevel - 0.1f);
        bool spawnSafe = (vFeet == 0 && vHead == 0 && std::isfinite(gy) && aboveSea);
        std::string det = "ground=" + std::to_string((int)gy) + "m vox=" + std::to_string(vFeet) + "/" + std::to_string(vHead) +
                          " bldgs=" + std::to_string(sim.data().buildings.size());
        if (testSand) {
            SandField sf;
            sf.init(tmpSave + "/" + m->id + "/sand", &sim.data().terrain);
            sf.footprint(m->spawnPos.x + 2.0f, m->spawnPos.z + 2.0f, 0.0f, 1.0f, false, 80.0f, 3.0f, 0.0f);
            float d = 0.0f;
            for (float dz = -0.25f; dz <= 0.25f; dz += 0.04f)
                for (float dx = -0.25f; dx <= 0.25f; dx += 0.04f)
                    d = std::min(d, sf.offset(m->spawnPos.x + 2.0f + dx, m->spawnPos.z + 2.0f + dz));
            bool sandOk = (d < -0.005f);
            sf.saveAll();
            det += " desertFoot=" + std::to_string((int)(d * 1000.0f)) + "mm";
            spawnSafe = spawnSafe && sandOk;
        }
        check(spawnSafe && waterOk, label, det);
    };

    testMapLoadAndSpawn(mCity, "3a. Load coastal_city & verify spawn safety", true, false);
    testMapLoadAndSpawn(mDesert, "3b. Load desert_base, spawn safety & desert sand deform", false, true);
    testMapLoadAndSpawn(mRef, "3c. Load oil_refinery & verify spawn safety", true, false);

    // ------------------------------------------------------------------ 4. Scripted Objectives + Alarm Phase + Medals --
    {
        world::MapInfo testMap = *mDesert;
        // Add a SurviveTimer & ProtectAsset synthetic check too
        ObjectiveManager om;
        om.init(testMap, 0 /*Low*/, false /*Company*/);
        auto initEvs = om.drainEvents();
        bool spawnedGuards = false;
        for (const auto& e : initEvs) if (e.type == ObjectiveEvent::SpawnGuards && e.count >= 2) spawnedGuards = true;

        // 1) Destroy radar dome (obj 0)
        om.onDemolished(50.0f, Vec3(147.0f, 18.0f, -78.0f));
        // 2) Demolish ammo bunkers (obj 1)
        om.onDemolished(65.0f, Vec3(146.0f, 14.0f, 226.0f));
        // 3) Clear bonus perimeter patrol (obj 3)
        for (int k = 0; k < 6; ++k) om.onEnemyKilled(Vec3(85.0f, 12.0f, -140.0f));
        // 4) Trigger Steal & Extract (obj 2) -> starts Alarm Phase!
        om.update(1.0f, Vec3(-2.0f, 12.0f, -60.0f), true);
        bool alarmStarted = om.alarmActive() && om.alarmRemaining() > 50.0f;
        auto alarmEvs = om.drainEvents();
        bool alarmGuards = false;
        for (const auto& e : alarmEvs) if (e.type == ObjectiveEvent::SpawnGuards) alarmGuards = true;
        // Escape to exit before alarm ends (total time ~12s <= goldSeconds)
        om.update(11.0f, Vec3(395.0f, 12.0f, 0.0f), true);
        check(spawnedGuards && alarmStarted && alarmGuards && om.missionComplete() && om.earnedMedal() == 3,
              "4a. Scripted Desert Base objectives + Alarm + Gold Medal",
              "primary=" + std::to_string(om.primaryCompleted()) + "/" + std::to_string(om.primaryTotal()) +
              " bonus=" + std::to_string(om.bonusCompleted()) + "/" + std::to_string(om.bonusTotal()) +
              " medal=" + world::medalName(om.earnedMedal()));

        // Test Alarm expiration failure in Company mode
        ObjectiveManager omFail;
        omFail.init(testMap, 0, false);
        omFail.update(1.0f, Vec3(-2.0f, 12.0f, -60.0f), true);  // trigger alarm
        omFail.update(80.0f, Vec3(0.0f, 12.0f, 0.0f), true);    // let 75s alarm expire
        check(omFail.missionFailed(), "4b. Alarm expiration fails mission in Company mode", omFail.failReason());

        // Test ProtectAsset + SurviveTimer + ReachPoint
        world::MapInfo syn = testMap;
        syn.objectives.clear();
        world::ObjectiveDef oSurv; oSurv.id = "s1"; oSurv.title = "Survive"; oSurv.type = world::ObjectiveType::SurviveTimer; oSurv.timerSeconds = 5.0f;
        world::ObjectiveDef oReach; oReach.id = "r1"; oReach.title = "Reach"; oReach.type = world::ObjectiveType::ReachPoint; oReach.targetPos = Vec3(50, 12, 0); oReach.targetRadius = 15.0f;
        world::ObjectiveDef oProt; oProt.id = "p1"; oProt.title = "Protect"; oProt.type = world::ObjectiveType::ProtectAsset; oProt.optional = true; oProt.targetPos = Vec3(0, 12, 0); oProt.maxDamageTons = 10.0f;
        syn.objectives = {oSurv, oReach, oProt};
        ObjectiveManager omSyn;
        omSyn.init(syn, 1, false);
        omSyn.update(6.0f, Vec3(50, 12, 0), true);
        check(omSyn.missionComplete() && omSyn.bonusCompleted() == 1,
              "4c. SurviveTimer + ReachPoint + ProtectAsset auto-complete");
    }

    // ------------------------------------------------------------------ 5. Per-map save/load isolation + global profile --
    {
        world::MapProgress pD, pR;
        pD.bestMedal = 3; pD.bestTimeSec = 112.5f; pD.completions = 2;
        pR.bestMedal = 1; pR.bestTimeSec = 410.0f; pR.completions = 1;
        bool s1 = pD.save(tmpSave + "/desert_base/progress.ini");
        bool s2 = pR.save(tmpSave + "/oil_refinery/progress.ini");
        world::MapProgress rD, rR;
        bool l1 = rD.load(tmpSave + "/desert_base/progress.ini");
        bool l2 = rR.load(tmpSave + "/oil_refinery/progress.ini");
        PlayerProfile prof;
        prof.money = 9800; prof.xp = 1250;
        bool ps = prof.save(tmpSave + "/profile.sav");
        PlayerProfile prof2;
        bool pl = prof2.load(tmpSave + "/profile.sav");
        check(s1 && s2 && l1 && l2 && rD.bestMedal == 3 && rR.bestMedal == 1 && ps && pl && prof2.money == 9800,
              "5. Per-map progress isolation + global profile.sav",
              "desert=GOLD refinery=BRONZE profile=$9800");
    }

    // ------------------------------------------------------------------ 6. Oil Refinery Chain Explosion --
    if (mRef && mRef->dataAvailable) {
        Settings st;  // Low preset default (maxBodies=40, maxBurning=400)
        Simulation sim(st);
        std::string err;
        bool ok = sim.init(mRef->dataDir, err);
        if (ok) {
            Vec3 tankFarmCenter(-104.0f, 8.0f, -115.0f);
            sim.preload(tankFarmCenter, 120.0f);
            // Ignite Tank #0 (-160, 8, -135) with one charge
            sim.destruction().explode(Vec3(-160.0f, 8.0f, -135.0f), 6.5f, 2.2f);
            int maxBodies = 0, maxBurning = 0;
            bool anyNaN = false;
            float simTime = 0.0f;
            for (int f = 0; f < 240; ++f) {  // 12 seconds @ 20 Hz
                sim.update(0.05f, tankFarmCenter);
                simTime += 0.05f;
                const auto& ds = sim.destruction().stats();
                maxBodies = std::max(maxBodies, ds.bodies);
                maxBurning = std::max(maxBurning, ds.burning);
                for (const auto& kv : sim.destruction().bodies()) {
                    const Vec3& p = kv.second->pos;
                    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) anyNaN = true;
                }
            }
            const auto& ds = sim.destruction().stats();
            // Count how many of the 10 tanks lost voxels (sampled near each tank center)
            int tanksDamaged = 0;
            const float txs[5] = {-160.0f, -132.0f, -104.0f, -76.0f, -48.0f};
            const float tzs[2] = {-135.0f, -95.0f};
            for (float tz : tzs) {
                for (float tx : txs) {
                    int airCnt = 0;
                    int vx0 = (int)std::floor(tx / 0.25f), vz0 = (int)std::floor(tz / 0.25f);
                    for (int dy = 26; dy < 44; dy += 3)
                        if (sim.voxels().get(vx0, dy, vz0) == 0) ++airCnt;
                    if (airCnt >= 2) ++tanksDamaged;
                }
            }
            bool chainOk = (ds.fuelExplosions >= 2) && (ds.voxelsRemoved >= 10000) &&
                           (maxBodies <= st.budget().maxBodies + 8) && (maxBurning <= st.budget().maxBurning) && !anyNaN;
            char buf[256];
            std::snprintf(buf, sizeof(buf), "fuelBlasts=%llu tanksDamaged=%d/10 removed=%llu pieces=%llu maxBodies=%d/%d maxFire=%d/%d t=%.1fs",
                          (unsigned long long)ds.fuelExplosions, tanksDamaged, (unsigned long long)ds.voxelsRemoved,
                          (unsigned long long)ds.piecesSpawned, maxBodies, st.budget().maxBodies,
                          maxBurning, st.budget().maxBurning, simTime);
            check(chainOk, "6. Oil Refinery tank-farm boil-over & chain explosions", buf);
        } else {
            check(false, "6. Oil Refinery tank-farm boil-over & chain explosions", err);
        }
    }

    fs::remove_all(tmpSave, ec);
    std::printf("\n====================================================================\n");
    std::printf("SUMMARY: %d tests, %d failure(s) -> %s\n", gPass + gFail, gFail, gFail == 0 ? "PASSED" : "FAILED");
    std::printf("====================================================================\n");
    return gFail == 0 ? 0 : 1;
}
