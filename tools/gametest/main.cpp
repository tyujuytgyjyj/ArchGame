// Headless game test: runs the real Game (menus, player, all six tools, FX,
// audio mixer, HUD) with scripted input and no renderer.
//   gametest <worldDir>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "core/Log.h"
#include "game/Game.h"
#include "game/SandField.h"
#include "flight/FlightModel.h"
#include "world/WorldData.h"

using namespace ag;

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: gametest <worldDir>\n"); return 2; }
    logInit("gametest.log");
    Game g;
    g.start(argv[1], "gametest_settings.ini");
    Input in;
    const float dt = 1.0f / 60.0f;
    auto frame = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.update(dt, in, 1280, 720);
            in.beginFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    };
    double t0 = nowSeconds();
    while (g.state() == GameState::Loading && nowSeconds() - t0 < 600) frame(1);
    if (g.state() != GameState::MainMenu) { std::printf("FAILED: state %d after loading\n", (int)g.state()); return 1; }
    std::printf("loaded in %.1fs, main menu ui vertices %zu\n", nowSeconds() - t0, g.ui().vertices().size());
    frame(600);   // idle in the main menu for 10 s
    // click "Sandbox" (the button's position comes from the menu layout of the last frame)
    if (!g.menuButtonCentre("sandbox", in.mouseX, in.mouseY)) { std::printf("FAILED: no Sandbox button in the main menu\n"); return 1; }
    in.keyDown(1); frame(1); in.keyUp(1); frame(1);
    int fails = 0;
    auto waitPlaying = [&](const char* what) {
        double w0 = nowSeconds();
        while (g.state() == GameState::Spawning && nowSeconds() - w0 < 40) frame(1);
        if (g.state() != GameState::Playing) { std::printf("FAILED: %s did not reach Playing (state %d)\n", what, (int)g.state()); ++fails; return false; }
        std::printf("%s: playing after %.2fs\n", what, nowSeconds() - w0);
        return true;
    };
    auto checkSpawn = [&](const char* what) {
        Game::SpawnPoint sp = g.airbaseSpawn();
        Vec3 f0 = g.player().feet();
        float dist = std::hypot(f0.x - sp.feet.x, f0.z - sp.feet.z);
        float minY = 1e9f, maxY = -1e9f;
        int grounded = 0;
        for (int k = 0; k < 18; ++k) {   // 3 s without input
            frame(10);
            Vec3 f = g.player().feet();
            minY = std::min(minY, f.y); maxY = std::max(maxY, f.y);
            grounded += g.player().onGround();
        }
        Vec3 f = g.player().feet();
        float ground = g.sim()->terrain().height(f.x, f.z);
        bool inVoxel = false;
        for (float y = f.y + 0.1f; y < f.y + 1.8f; y += 0.25f)
            if (g.sim()->voxels().get((int)std::floor(f.x / VS), (int)std::floor(y / VS), (int)std::floor(f.z / VS))) inVoxel = true;
        std::printf("%s: feet (%.2f %.2f %.2f), %.1f m from the airbase spawn, ground %.2f, y range %.3f, grounded %d/18, in voxel %d, health %.0f\n",
                    what, f.x, f.y, f.z, dist, ground, maxY - minY, grounded, (int)inVoxel, g.health());
        if (dist > 30.0f) { std::printf("FAILED: %s not at the airbase\n", what); ++fails; }
        if (maxY - minY > 0.15f) { std::printf("FAILED: %s player moved vertically after spawning\n", what); ++fails; }
        if (grounded < 16) { std::printf("FAILED: %s player not standing\n", what); ++fails; }
        if (inVoxel) { std::printf("FAILED: %s player inside voxels\n", what); ++fails; }
        if (f.y < ground - 0.05f) { std::printf("FAILED: %s player below the terrain\n", what); ++fails; }
    };
    if (!waitPlaying("first spawn")) return 1;
    checkSpawn("first spawn");
    const bool quick = std::getenv("GT_AIR") != nullptr;   // GT_AIR=1: only the aircraft section
    if (!quick) {
    // death -> automatic respawn at the airbase
    g.damage(1000.0f, "test");
    if (g.state() != GameState::Dead) { std::printf("FAILED: damage did not kill\n"); ++fails; }
    frame(60 * 7);
    if (waitPlaying("respawn")) checkSpawn("respawn");
    // block the spawn point with a concrete cube and respawn: a free spot nearby must be used
    {
        Game::SpawnPoint sp = g.airbaseSpawn();
        uint8_t concrete = 0;
        for (int i = 1; i < 256; ++i)
            if (g.sim()->data().palette[i].material == 1) { concrete = (uint8_t)i; break; }
        int bx = (int)std::floor(sp.feet.x / VS), by = (int)std::floor(sp.feet.y / VS), bz = (int)std::floor(sp.feet.z / VS);
        for (int y = 0; y < 12; ++y)
            for (int z = -6; z <= 6; ++z)
                for (int x = -6; x <= 6; ++x) g.sim()->voxels().set(bx + x, by + y, bz + z, concrete);
        g.damage(1000.0f, "test");
        frame(60 * 7);
        if (waitPlaying("blocked respawn")) checkSpawn("blocked respawn");
    }
    // die far away (the airbase area unloads), then respawn: the game must stream it back first
    {
        const world::Poi* dc = g.sim()->data().findPoi("downtown_center");
        Vec3 far = dc ? Vec3(dc->x, dc->y + 1.0f, dc->z) : Vec3(0, 20, 0);
        g.player().setFly(true);
        g.player().teleport(far);
        frame(240);
        std::printf("far away: %.0f m from the airbase, %d regions loaded\n", length(g.player().feet() - g.airbaseSpawn().feet),
                    g.sim()->voxels().stats().loadedRegions);
        g.player().setFly(false);
        g.damage(1000.0f, "test");
        frame(60 * 7);
        if (waitPlaying("respawn from far away")) checkSpawn("respawn from far away");
    }
    // idle in the menu again (world keeps streaming around the airbase), then play
    in.keyDown(27); frame(1); in.keyUp(27); frame(2);
    if (!g.menuButtonCentre("p_menu", in.mouseX, in.mouseY)) { std::printf("FAILED: no Main menu button in the pause menu\n"); ++fails; }   // looked up by id: layout independent
    in.keyDown(1); frame(1); in.keyUp(1); frame(2);
    if (g.state() != GameState::MainMenu) { std::printf("FAILED: could not return to the main menu (state %d)\n", (int)g.state()); ++fails; }
    frame(300);
    if (!g.menuButtonCentre("sandbox", in.mouseX, in.mouseY)) { std::printf("FAILED: no Sandbox button in the main menu\n"); ++fails; }
    in.keyDown(1); frame(1); in.keyUp(1); frame(1);
    if (waitPlaying("play again")) checkSpawn("play again");
    std::printf("playing; player at %.1f %.1f %.1f\n", g.player().feet().x, g.player().feet().y, g.player().feet().z);
    // walk forward for 2 s
    in.keyDown('W'); frame(120); in.keyUp('W'); frame(1);
    std::printf("after walking: %.1f %.1f %.1f, on ground %d\n", g.player().feet().x, g.player().feet().y, g.player().feet().z,
                (int)g.player().onGround());
    for (int t = 0; t < (int)Tool::Count; ++t) {
        in.keyDown('1' + t); frame(1); in.keyUp('1' + t); frame(1);
        // look slightly down and use the tool a few times
        for (int k = 0; k < 4; ++k) {
            in.mouseDY = 15; frame(1);
            in.keyDown(1); frame(2); in.keyUp(1); frame(20);
        }
        if (t == 0) { in.keyDown('G'); frame(1); in.keyUp('G'); frame(120); }
        if (t == 3) { in.mouseDX = 400; frame(30); in.keyDown(2); frame(1); in.keyUp(2); frame(60); }
        const FrameData& F = g.frame();
        std::printf("tool %-16s cubes %zu particles %zu lights %zu props %zu bodies %d debris %d\n", toolName((Tool)t), F.cubes.size(),
                    F.particles.size(), F.lights.size(), F.props.size(), g.sim()->destruction().stats().bodies,
                    g.sim()->destruction().stats().debris);
        if (!finite3(g.player().feet())) { std::printf("FAILED: player position not finite\n"); ++fails; }
    }
    // fly, pause, settings tabs, resume
    in.keyDown('V'); frame(1); in.keyUp('V'); in.keyDown(32); frame(60); in.keyUp(32); frame(1);
    in.keyDown(27); frame(1); in.keyUp(27); frame(2);
    if (g.state() != GameState::Paused) { std::printf("FAILED: Esc did not pause\n"); ++fails; }
    if (!g.menuButtonCentre("p_settings", in.mouseX, in.mouseY)) { std::printf("FAILED: no Options button in the pause menu\n"); ++fails; }
    in.keyDown(1); frame(1); in.keyUp(1); frame(2);
    for (int tab = 0; tab < 5; ++tab) frame(2);
    in.keyDown(27); frame(1); in.keyUp(27); frame(2);
    in.keyDown(27); frame(1); in.keyUp(27); frame(2);
    if (g.state() != GameState::Playing) { std::printf("FAILED: could not resume\n"); ++fails; }
    frame(120);
    // ---- sand: walk on a real beach, prints must appear and be saved
    {
        const world::Terrain& T = g.sim()->data().terrain;
        Vec3 beach;
        bool found = false;
        Vec3 sp = g.airbaseSpawn().feet;
        for (int r = 0; r < 1500 && !found; r += 4)
            for (int k = 0; k < 64 && !found; ++k) {
                float a = k * 6.2831853f / 64;
                float x = sp.x + std::cos(a) * r * 2, z = sp.z + std::sin(a) * r * 2;
                int ix = (int)((x - T.originX) / T.spacing), iz = (int)((z - T.originZ) / T.spacing);
                if (ix < 2 || iz < 2 || ix >= T.n - 2 || iz >= T.n - 2) continue;
                bool all = true;
                for (int dz = -2; dz <= 2; ++dz)
                    for (int dx = -2; dx <= 2; ++dx)
                        all = all && T.surface[(size_t)(iz + dz) * T.n + ix + dx] == world::SURF_SAND;
                float h = T.heightAt(x, z);
                if (all && h > T.seaLevel + 1.5f && h < T.seaLevel + 6.0f) { beach = Vec3(x, h + 0.1f, z); found = true; }
            }
        if (!found) { std::printf("FAILED: no beach found\n"); ++fails; }
        else {
            g.player().setFly(false);
            g.player().teleport(beach);
            frame(120);
            int before = g.sand()->stampsThisSession();
            in.keyDown('W'); frame(150); in.keyUp('W'); frame(30);
            int prints = g.sand()->stampsThisSession() - before;
            Vec3 f = g.player().feet();
            float deepest = 0;
            for (float dz = -4; dz <= 4; dz += 0.05f)
                for (float dx = -4; dx <= 4; dx += 0.05f) deepest = std::min(deepest, g.sand()->offset(f.x + dx, f.z + dz));
            std::printf("sand: beach at %.0f %.0f, %d footprints while walking 2.5 s, deepest %.1f mm, %d tiles resident\n", beach.x,
                        beach.z, prints, deepest * 1000, g.sand()->residentFine());
            if (prints < 3 || deepest > -0.008f) { std::printf("FAILED: walking on sand left no prints\n"); ++fails; }
            g.sand()->saveAll();
            std::printf("sand: %d tiles saved (%.1f KB)\n", g.sand()->savedTiles(), g.sand()->savedBytes() / 1024.0);
            if (g.sand()->savedTiles() < 1) { std::printf("FAILED: sand tiles not saved\n"); ++fails; }
        }
    }
    // ---- lighting at sunset, dusk, night and dawn (real lighting code + a CPU copy of the tonemapper)
    {
        auto lum = [](const Vec3& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
        auto aces = [](float x) { float v = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f); return std::clamp(v, 0.0f, 1.0f); };
        auto display = [&](Vec3 hdr, float night, float expo) {
            hdr = hdr * expo;
            float l = lum(hdr);
            float sc = std::clamp(1 - l / 0.05f, 0.0f, 1.0f) * night * 0.5f;
            hdr = hdr * (1 - sc) + Vec3(0.8f, 0.92f, 1.12f) * (l * sc);
            Vec3 c(aces(hdr.x), aces(hdr.y), aces(hdr.z));
            return Vec3(std::pow(c.x, 1 / 2.2f), std::pow(c.y, 1 / 2.2f), std::pow(c.z, 1 / 2.2f));
        };
        struct Case { const char* name; float h; };
        const Case cases[] = {{"golden hour", 17.4f}, {"sunset", 17.95f}, {"dusk", 18.5f}, {"night", 23.5f}, {"dawn", 5.6f}, {"sunrise", 6.2f}};
        float prevDay = 1;
        std::printf("lighting (albedo 0.25 ground; display values 0..1 after exposure + ACES + gamma)\n");
        for (const Case& c : cases) {
            g.setHours(c.h);
            frame(2);
            const SceneLighting& L = g.frame().light;
            [[maybe_unused]] float amb = lum(L.ambientSky) * 0.7f + lum(L.ambientGround) * 0.3f;
            Vec3 key = L.sunColor * 0.6f;
            Vec3 litC = (key + L.ambientSky * 0.7f) * 0.25f, shadC = L.ambientSky * 0.7f * 0.25f;
            float avg = lum(litC) * 0.6f + lum(shadC) * 0.4f + 1e-5f;
            float expo = std::clamp(L.exposureKey / avg, L.exposureMin, L.exposureMax) * L.exposure;
            // street lamp 8.4 m above the ground, 22 m radius, warm (only on at night)
            float lampOn = std::clamp((L.night - 0.15f) / 0.35f, 0.0f, 1.0f);
            float d = 8.4f, q = d / 22.0f, w = std::max(0.0f, 1 - q * q * q * q);
            Vec3 lampC = Vec3(1.0f, 0.72f, 0.42f) * (7.0f * lampOn * w * w / (1 + d * d * 0.35f)) * 0.25f + shadC;
            Vec3 dl = display(litC, L.night, expo), ds = display(shadC, L.night, expo), dp = display(lampC, L.night, expo);
            std::printf("  %-11s %5.2fh night %.2f exp %.2f | lit %.2f %.2f %.2f | shadow %.3f %.3f %.3f | lamp pool %.2f %.2f %.2f\n",
                        c.name, c.h, L.night, expo, dl.x, dl.y, dl.z, ds.x, ds.y, ds.z, dp.x, dp.y, dp.z);
            if (c.h > 20 || c.h < 5.0f) {
                if (lum(ds) > 0.09f) { std::printf("FAILED: night shadows are not dark\n"); ++fails; }
                if (lum(dp) < lum(ds) * 4) { std::printf("FAILED: lamps do not stand out at night\n"); ++fails; }
                if (!(dp.x > dp.z + 0.05f && dl.z >= dl.x)) { std::printf("FAILED: night is a single hue (warm lamps vs cool moonlight)\n"); ++fails; }
            }
            if (std::string(c.name) == "dusk" && lum(dl) > prevDay) { std::printf("FAILED: dusk brighter than sunset\n"); ++fails; }
            prevDay = lum(dl);
        }
    }

    }   // !quick
    // ---- aircraft: parked at the airbase, enter / exit, takeoff, guns, bombs, crash into a hangar
    {
        using namespace ag::flight;
        auto& planes = g.planes();
        std::printf("aircraft: %zu types, %zu parked\n", g.aircraftTypes().size(), planes.size());
        if (planes.size() < 3) { std::printf("FAILED: expected 3 aircraft at the airbase\n"); ++fails; }
        g.player().setFly(false);
        g.player().teleport(g.airbaseSpawn().feet + Vec3(0, 0.05f, 0));
        frame(120);
        for (auto& p : planes) {
            Vec3 a = p.fm.pos;
            frame(30);
            float drift = length(p.fm.pos - a);
            bool inVox = false;
            for (const Vec3& pr : std::vector<Vec3>{p.fm.worldPoint(Vec3(0, 0, 0)), p.fm.worldPoint(Vec3(0, -0.3f, 0))})
                if (g.sim()->voxels().get((int)std::floor(pr.x / VS), (int)std::floor(pr.y / VS), (int)std::floor(pr.z / VS))) inVox = true;
            std::printf("  %-26s at (%.1f %.1f %.1f) heading %.0f, wheels on ground %d, drift %.3f m, inside voxels %d\n", p.fm.def()->name.c_str(),
                        p.fm.pos.x, p.fm.pos.y, p.fm.pos.z, p.fm.heading(), p.fm.wheelsOnGround(), drift, (int)inVox);
            if (p.fm.wheelsOnGround() < 2 || drift > 0.05f || inVox) { std::printf("FAILED: %s not parked properly\n", p.fm.def()->name.c_str()); ++fails; }
        }
        // the P-51: walk up to it, F to climb in, F to climb out
        int mustang = -1;
        for (size_t i = 0; i < planes.size(); ++i)
            if (planes[i].fm.def()->name.find("P-51") != std::string::npos) mustang = (int)i;
        if (mustang < 0) { std::printf("FAILED: no P-51\n"); ++fails; }
        else {
            Plane& P = planes[mustang];
            Vec3 side = P.fm.rot.rotate(Vec3(1, 0, 0));
            g.player().teleport(P.fm.pos + side * 3.0f + Vec3(0, -1.2f, 0));
            frame(30);
            in.keyDown('F'); frame(1); in.keyUp('F'); frame(5);
            if (g.occupiedPlane() != mustang) { std::printf("FAILED: F did not enter the P-51\n"); ++fails; }
            frame(30);
            if (!P.fm.engineRunning || P.fm.rpm < 100.0f) {
                std::printf("FAILED: parked P-51 engine did not start after entering (engineRunning=%d, rpm=%.1f)\n", (int)P.fm.engineRunning, P.fm.rpm);
                ++fails;
            }
            in.keyDown('I'); frame(1); in.keyUp('I'); frame(10);
            if (P.fm.engineRunning) { std::printf("FAILED: I did not stop the P-51 engine\n"); ++fails; }
            in.keyDown('I'); frame(1); in.keyUp('I'); frame(30);
            if (!P.fm.engineRunning || P.fm.rpm < 100.0f) { std::printf("FAILED: I did not restart the P-51 engine\n"); ++fails; }
            std::printf("  in the cockpit: %zu meshes, %zu light sources, HUD %zu ui vertices\n", g.frame().meshes.size(), g.frame().lightSources.size(),
                        g.ui().vertices().size());
            if (g.frame().meshes.size() < 20) { std::printf("FAILED: aircraft meshes missing from the frame\n"); ++fails; }
            in.keyDown('F'); frame(1); in.keyUp('F'); frame(30);
            if (g.occupiedPlane() != -1) { std::printf("FAILED: F did not leave the P-51\n"); ++fails; }
            std::printf("  climbed out at (%.1f %.1f %.1f), on ground %d\n", g.player().feet().x, g.player().feet().y, g.player().feet().z, (int)g.player().onGround());
            // takeoff from the runway threshold (north), climb, strafe, bomb
            const world::Poi* rs = g.sim()->data().findPoi("runway_start");
            Vec3 rwy = rs ? Vec3(rs->x, rs->y, rs->z - 60.0f) : P.parkPos;
            g.player().teleport(rwy + Vec3(30, 0.2f, 0));
            frame(60);
            P.fm.init(P.fm.def(), Vec3(rwy.x, g.sim()->terrain().height(rwy.x, rwy.z), rwy.z), 3.14159265f, true, 0);
            frame(2);
            P.fm.pos.y += 0.0f;
            g.enterPlane(mustang);
            Game::FlightTestInput fi;
            fi.throttle = 1.0f;
            fi.flaps = 1;
            fi.gear = 1;
            float iInt = 0, t = 0, liftoff = -1, rollStart = P.fm.pos.z;
            float groundY = g.sim()->terrain().height(P.fm.pos.x, P.fm.pos.z);
            int shotsBefore = g.airStats().shots, hitsBefore = g.airStats().hits;
            float maxAlt = 0;
            for (int i = 0; i < 60 * 80 && g.occupiedPlane() == mustang; ++i) {
                const FlightModel& fm = P.fm;
                float V = std::max(fm.tas(), 10.0f);
                float gamma = std::asin(std::clamp(fm.vel.y / V, -1.0f, 1.0f)) * 57.2958f;
                float agl = fm.pos.y - groundY;
                float target = agl < 250 ? 7.0f : std::clamp((300.0f - agl) * 0.04f, -4.0f, 4.0f);
                if (t > 48 && t < 51) target = -7.0f;   // shallow strafing dive
                fi.fire = t > 49.0f && t < 51.0f;
                fi.bomb = t > 60.0f && t < 60.3f;
                float q = fm.pitchRate();
                float gq = std::clamp(9000.0f / std::max(0.5f * 1.2f * V * V, 500.0f), 0.25f, 3.0f);
                if (fm.onGround()) {
                    fi.pitch = fm.ias() * 3.6f > 175.0f ? std::clamp(0.05f * (10.0f - fm.pitchDeg()) - 0.3f * q, -0.3f, 0.35f) : -0.1f;   // tail up, then rotate
                    iInt = 0;
                } else {
                    float err = target - gamma;
                    iInt = std::clamp(iInt + err * dt * 0.02f * gq, -0.8f, 0.8f);
                    fi.pitch = std::clamp((0.05f * err - 0.5f * q) * gq + iInt, -1.0f, 1.0f);
                    float aDeg = fm.alpha * 57.2958f;   // stay well clear of the stall (17 deg)
                    if (aDeg > 10.0f) { fi.pitch = std::max(-0.4f, std::min(fi.pitch, (10.0f - aDeg) * 0.08f * gq)); iInt = std::min(iInt, fi.pitch); }
                    if (liftoff < 0) { liftoff = t; std::printf("  P-51 lift-off after %.1f s, %.0f m roll, %.0f km/h IAS\n", t, std::fabs(fm.pos.z - rollStart), fm.ias() * 3.6f); }
                }
                fi.roll = std::clamp(0.05f * (0.0f - fm.bankDeg()) - 0.4f * fm.rollRate(), -1.0f, 1.0f);
                float he = 0.0f - fm.heading();
                while (he > 180) he -= 360;
                while (he < -180) he += 360;
                fi.yaw = std::clamp(0.08f * he - 0.6f * fm.yawRate(), -1.0f, 1.0f);
                if (agl > 30) { fi.gear = 0; fi.flaps = 0; }
                fi.throttle = agl > 150 ? 0.8f : 1.0f;
                g.debugFlightInput(fi);
                frame(1);
                t += dt;
                maxAlt = std::max(maxAlt, agl);
                if (std::getenv("GT_TRACE") && i % 30 == 0)
                    std::printf("    t %5.1f ias %4.0f agl %6.1f gamma %+5.1f pitch %+5.1f bank %+6.1f alpha %+5.1f G %+4.1f gnd %d stick %+.2f %+.2f %+.2f\n", t,
                                fm.ias() * 3.6f, agl, gamma, fm.pitchDeg(), fm.bankDeg(), fm.alpha * 57.3f, fm.gLoad, fm.wheelsOnGround(), fi.pitch, fi.roll, fi.yaw);
            }
            std::printf("  flight: max %.0f m above the runway, %d rounds fired, %d hits, %d bombs dropped, %d bomb impacts, plane %s\n", maxAlt,
                        g.airStats().shots - shotsBefore, g.airStats().hits - hitsBefore, g.airStats().bombs, g.airStats().bombHits,
                        P.wreck ? "destroyed" : "intact");
            if (liftoff < 0 || maxAlt < 200) { std::printf("FAILED: the P-51 did not take off and climb\n"); ++fails; }
            if (g.airStats().shots - shotsBefore < 50 || g.airStats().hits - hitsBefore < 10) { std::printf("FAILED: strafing\n"); ++fails; }
            if (g.airStats().bombs < 1 || g.airStats().bombHits < 1) { std::printf("FAILED: bombing\n"); ++fails; }
            if (P.wreck) { std::printf("FAILED: the P-51 crashed during the test flight\n"); ++fails; }
            // crash into a hangar at 400 km/h: the aircraft is destroyed, the hangar wall is broken, the pilot dies
            if (g.state() == GameState::Playing) {
                if (g.occupiedPlane() != mustang) g.enterPlane(mustang);
                Vec3 hz(-2125.0f, 0, 1780.0f);
                float gy = g.sim()->terrain().height(hz.x, hz.z);
                g.player().teleport(Vec3(-2200.0f, gy + 0.1f, 1700.0f));
                frame(150);
                // the hangar next to the apron: fly into its west side at mid height
                const world::Building* hb = nullptr;
                float bestD = 1e9f;
                for (const world::Building& bd : g.sim()->data().buildings) {
                    float cx = (bd.x0 + bd.x1) * 0.5f, cz = (bd.z0 + bd.z1) * 0.5f;
                    float dd = std::hypot(cx - hz.x, cz - hz.z);
                    if (dd < bestD) { bestD = dd; hb = &bd; }
                }
                // from the east into the closed back wall (the doors face the runway)
                Vec3 start(-1900.0f, gy + 8.0f, hz.z);
                if (hb) start = Vec3(hb->x1 + 230.0f, std::min(hb->baseY + 8.0f, (hb->baseY + hb->topY) * 0.5f), (hb->z0 + hb->z1) * 0.5f);
                // park the aircraft at the start point (it is the streaming focus) and wait for the hangar to stream in
                P.fm.init(P.fm.def(), Vec3(start.x, g.sim()->terrain().height(start.x, start.z), start.z), -3.14159265f * 0.5f, true, 0);
                for (int w = 0; w < 900; ++w) {
                    VoxelHit vh = g.sim()->voxels().raycast(start, Vec3(-1, 0, 0), 400.0f);
                    if (vh.hit) break;
                    frame(1);
                }
                VoxelHit wall = g.sim()->voxels().raycast(start, Vec3(-1, 0, 0), 400.0f);
                Vec3 wp = start - Vec3(wall.t, 0, 0);

                if (hb) std::printf("  hangar: x %.0f..%.0f z %.0f..%.0f, base %.1f top %.1f\n", hb->x0, hb->x1, hb->z0, hb->z1, hb->baseY, hb->topY);
                auto countVox = [&]() {
                    int n = 0;
                    for (int y = (int)((wp.y - 6) / VS); y < (int)((wp.y + 6) / VS); ++y)
                        for (int z = (int)((wp.z - 6) / VS); z < (int)((wp.z + 6) / VS); ++z)
                            for (int x = (int)((wp.x - 8) / VS); x < (int)((wp.x + 2) / VS); ++x) n += g.sim()->voxels().get(x, y, z) != 0;
                    return n;
                };
                int before = countVox();
                std::printf("  crash target: wall at (%.1f %.1f %.1f), %s\n", wp.x, wp.y, wp.z, wall.hit ? "found" : "NOT FOUND");
                P.fm.init(P.fm.def(), start, -3.14159265f * 0.5f, false, 110.0f);
                P.probePrev.clear();
                fi = Game::FlightTestInput();
                fi.throttle = 1.0f;
                fi.gear = 0;
                int crashes = g.airStats().crashes;
                for (int i = 0; i < 60 * 4 && g.airStats().crashes == crashes; ++i) {
                    fi.pitch = std::clamp(0.03f * (start.y - P.fm.pos.y) - 0.02f * P.fm.vel.y - 0.3f * P.fm.pitchRate() + 0.05f, -1.0f, 1.0f);
                    fi.roll = std::clamp(-0.05f * P.fm.bankDeg(), -1.0f, 1.0f);
                    g.debugFlightInput(fi);
                    frame(1);
                }
                std::printf("  wreck at (%.1f %.1f %.1f)\n", P.fm.pos.x, P.fm.pos.y, P.fm.pos.z);
                frame(90);
                int after = countVox();
                std::printf("  crash into the hangar: aircraft %s, %d -> %d voxels in the wall area, game state %d\n", P.wreck ? "destroyed" : "INTACT",
                            before, after, (int)g.state());
                if (!wall.hit || !P.wreck || after >= before - 200 || g.state() != GameState::Dead) { std::printf("FAILED: crash into the hangar\n"); ++fails; }
                frame(60 * 7);
                waitPlaying("respawn after the crash");
            }
        }
    }
    std::printf("final: %s\n", g.sim() ? "ok" : "no sim");
    std::printf("%s\n", fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
