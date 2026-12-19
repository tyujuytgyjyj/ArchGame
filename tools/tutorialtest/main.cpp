// Tutorial test (Phase 11).
//   tutorialtest <worldDir> [--from <stage>]      run from the repository root (maps/, data/)
// The real game, driven only through its input (keys, mouse, menu clicks), in a scratch directory
// so the profile starts fresh:
// 1. maps/proving_ground is hidden: not among the maps a player can pick, still found by id.
// 2. profile.sav keeps tutorialCompleted.
// 3. First launch: the proving ground loads by itself and the tutorial starts at stage 1.
// 4. Every stage, in order, by doing what it asks - movement, fly mode, C4, rocket, rifle,
//    wrecking ball, car launcher, hammer, the yellow load-bearing column, the hose and the pool,
//    weather and console commands, and an arcade flight through three rings to a landing. Each
//    stage must not advance before its task is done.
// 5. The completion banner, then the maps (Company mode); tutorialCompleted is on disk.
// 6. A second launch does not start it again; Main Menu > Tutorial replays it on a rebuilt map;
//    Pause > Skip Tutorial leaves it; Settings > Gameplay > Replay Tutorial starts it too.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "core/Log.h"
#include "core/Settings.h"
#include "game/Campaign.h"
#include "game/Game.h"
#include "world/MapCatalog.h"

using namespace ag;
namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c, ...)                            \
    do {                                         \
        if (!(c)) {                              \
            std::printf("  FAIL: " __VA_ARGS__); \
            std::printf("\n");                   \
            ++fails;                             \
        } else {                                 \
            std::printf("  ok: " __VA_ARGS__);   \
            std::printf("\n");                   \
        }                                        \
    } while (0)

namespace {

struct Driver {
    Game& g;
    Input in;
    double simTime = 0;
    explicit Driver(Game& game) : g(game) { in.mouseCaptured = true; }
    int key(int action) const { return g.settings().controls.bind[action]; }
    void frame(int n = 1) {
        for (int i = 0; i < n; ++i) {
            g.update(1.0f / 60.0f, in, 1280, 720);
            in.beginFrame();
            simTime += 1.0 / 60.0;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    void seconds(float s) { frame((int)std::lround(s * 60.0f)); }
    void tap(int k) { in.keyDown(k); frame(1); in.keyUp(k); frame(2); }
    void tapAct(int a) { tap(key(a)); }
    void click(int button) { tap(button); }
    bool clickRect(const char* id) {
        float x, y;
        if (!g.menuButtonCentre(id, x, y)) return false;
        in.mouseX = x;
        in.mouseY = y;
        frame(1);
        tap(1);
        return true;
    }
    void typeText(const char* s) {
        for (const char* c = s; *c; ++c) { in.typed = (uint32_t)(unsigned char)*c; frame(1); }
        tap(13);
    }
    bool waitFor(float maxSec, const std::function<bool()>& f) {
        for (int i = 0; i < (int)(maxSec * 60); ++i) {
            if (f()) return true;
            frame(1);
        }
        return f();
    }
    bool waitPlaying(float maxSec) {
        double t0 = nowSeconds();
        frame(2);
        while (nowSeconds() - t0 < maxSec) {
            if (g.state() == GameState::Playing && g.sim()) return true;
            if (g.state() == GameState::LoadFailed) return false;
            frame(1);
            if (g.state() == GameState::Loading) std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        return false;
    }
    // walk on foot to within `dist` of p (horizontal), looking where we go
    bool walkTo(const Vec3& p, float dist, float maxSec = 20.0f) {
        int fwd = key(ACT_FORWARD);
        for (int i = 0; i < (int)(maxSec * 60); ++i) {
            Vec3 f = g.player().feet();
            if (std::hypot(p.x - f.x, p.z - f.z) < dist) { in.keyUp(fwd); frame(2); return true; }
            g.lookAt(Vec3(p.x, g.player().eye().y, p.z));
            in.keyDown(fwd);
            frame(1);
        }
        in.keyUp(fwd);
        frame(2);
        return false;
    }
    int stage() const { return g.tutorialStage(); }
    // the stage must still be open (task not done) - then do the rest and it must advance
    bool advancesTo(int s, float maxSec) { return waitFor(maxSec, [&] { return stage() >= s; }); }
};

const char* stageName(int s) { return Game::tutorialStageName(s); }

void prepareScratch(const fs::path& root, const fs::path& scratch) {
    std::error_code ec;
    fs::remove_all(scratch, ec);
    fs::create_directories(scratch / "world_save");
    for (auto& e : fs::directory_iterator(root)) {
        std::string n = e.path().filename().string();
        if (n == "world_save" || n == "build" || n.rfind(".", 0) == 0) continue;
        fs::create_symlink(fs::absolute(e.path()), scratch / n, ec);
    }
}

// ----------------------------------------------------------------- stages --

void stageMove(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutMove));
    d.seconds(1.0f);
    CHECK(d.stage() == Game::TutMove, "movement stage waits for the player");
    d.in.keyDown(d.key(ACT_SPRINT));
    d.in.keyDown(d.key(ACT_FORWARD));
    d.seconds(3.5f);
    d.tapAct(ACT_JUMP);
    d.seconds(1.0f);
    d.in.keyUp(d.key(ACT_FORWARD));
    d.in.keyUp(d.key(ACT_SPRINT));
    d.frame(2);
    CHECK(d.advancesTo(Game::TutFly, 6.0f), "walk 15 m, sprint and jump -> fly mode stage");
}

void stageFly(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutFly));
    d.tapAct(ACT_FLY);
    d.in.keyDown(d.key(ACT_JUMP));
    d.seconds(2.5f);
    d.in.keyUp(d.key(ACT_JUMP));
    d.frame(2);
    float agl = d.g.player().feet().y - d.g.sim()->terrain().height(d.g.player().feet().x, d.g.player().feet().z);
    std::printf("    flying %d, %.1f m above the ground\n", (int)d.g.player().flying(), agl);
    d.seconds(0.5f);
    CHECK(d.stage() == Game::TutFly, "still in fly mode: the stage waits for the landing");
    d.in.keyDown(d.key(ACT_CROUCH));   // back down first, as the hint says
    d.waitFor(6.0f, [&] {
        Vec3 f = d.g.player().feet();
        return f.y - d.g.sim()->terrain().height(f.x, f.z) < 0.6f;
    });
    d.in.keyUp(d.key(ACT_CROUCH));
    d.frame(2);
    d.tapAct(ACT_FLY);
    CHECK(d.advancesTo(Game::TutC4, 8.0f), "fly mode, rise, land on foot -> C4 stage");
}

void stageC4(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutC4));
    d.tapAct(ACT_TOOL1);
    d.g.lookAt(d.g.tutorialTarget());
    d.frame(2);
    d.click(1);
    d.seconds(0.3f);
    Vec3 near = d.g.player().feet();
    auto stepBack = [&] { d.walkTo(near + Vec3(0, 0, -11.0f), 0.8f); };   // ~16 m from the charge
    stepBack();
    d.tapAct(ACT_DETONATE);   // detonating before resizing: not enough
    d.seconds(1.5f);
    CHECK(d.stage() == Game::TutC4, "C4 stage waits until the size has been changed too (%d placed; health %.0f, state %d, size %d)",
          d.g.tutorialSignals().chargesPlaced, d.g.health(), (int)d.g.state(), d.g.settings().gameplay.explosiveSize);
    d.walkTo(near, 0.4f);
    d.click(2);
    d.g.lookAt(d.g.tutorialTarget() + Vec3(1.2f, 0.6f, 0));   // fresh brick beside the first hole
    d.frame(2);
    d.click(1);
    d.seconds(0.3f);
    stepBack();
    d.tapAct(ACT_DETONATE);
    bool ok = d.advancesTo(Game::TutRocket, 6.0f);
    const auto& sg = d.g.tutorialSignals();
    CHECK(ok, "place, resize, detonate -> rocket stage (placed %d, resized %d, detonations %d)", sg.chargesPlaced, sg.chargeResized,
          sg.detonations);
}

void stageRocket(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutRocket));
    d.tapAct(ACT_TOOL2);
    d.g.lookAt(d.g.tutorialTarget());
    d.frame(3);
    d.click(1);
    CHECK(d.advancesTo(Game::TutRifle, 8.0f), "rocket on the target house -> rifle stage (hit %.1f m from the target)",
          length(d.g.tutorialSignals().lastRocketHit - Vec3(-45, 8, -228)));
}

void stageRifle(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutRifle));
    d.tapAct(ACT_TOOL3);
    Vec3 t = d.g.tutorialTarget();
    for (int i = 0; i < 3; ++i) {
        d.g.lookAt(Vec3(t.x + 1.6f, 7.0f, t.z - 4.0f));
        d.frame(2);
        d.click(1);
        d.seconds(0.25f);
    }
    d.seconds(0.5f);
    CHECK(d.stage() == Game::TutRifle, "rifle stage waits for the reload (%d hits)", d.g.tutorialSignals().rifleHits);
    d.tapAct(ACT_RELOAD);
    CHECK(d.advancesTo(Game::TutBall, 6.0f), "three hits and a reload -> wrecking ball stage");
}

void stageBall(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutBall));
    d.tapAct(ACT_TOOL4);
    Vec3 t = d.g.tutorialTarget();
    d.g.lookAt(t);
    d.frame(2);
    d.click(1);
    d.seconds(2.0f);
    CHECK(d.stage() == Game::TutBall, "a hanging ball is not a hit yet");
    d.walkTo(Vec3(t.x, 6.0f, t.z - 9.0f), 1.0f, 12.0f);   // drag it into the house
    bool ok = d.advancesTo(Game::TutCar, 10.0f);
    CHECK(ok, "the ball smashes into the house -> car launcher stage (%d ball contacts)", d.g.tutorialSignals().ballHits);
}

void stageCar(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutCar));
    d.tapAct(ACT_TOOL5);
    d.g.lookAt(d.g.tutorialTarget());
    d.frame(2);
    d.click(1);
    CHECK(d.advancesTo(Game::TutHammer, 5.0f), "a car launched -> hammer stage");
}

void stageHammer(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutHammer));
    d.tapAct(ACT_TOOL6);
    for (int i = 0; i < 3; ++i) {
        d.g.lookAt(d.g.tutorialTarget() + Vec3(0, 0.3f * i, 0));
        d.frame(2);
        d.click(1);
        d.seconds(0.45f);
        if (i == 1) CHECK(d.stage() == Game::TutHammer, "two blows are not three");
    }
    CHECK(d.advancesTo(Game::TutColumn, 5.0f), "three hammer blows -> column stage (%d hits)", d.g.tutorialSignals().hammerHits);
}

void stageColumn(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutColumn));
    Game& g = d.g;
    const uint32_t pav = g.tutorialPavilion();
    Vec3 col = g.tutorialTarget();
    d.walkTo(Vec3(col.x + 3.6f, 6.0f, col.z), 0.5f);
    const BuildingStructure* bs = g.sim()->destruction().structural().getGraph(pav);
    std::printf("    pavilion building %u, structural graph %s (%d elements)\n", pav, bs ? "built" : "MISSING", bs ? (int)bs->elements.size() : 0);
    CHECK(pav != 0 && bs && !bs->elements.empty(), "the intact pavilion has a structural graph by the time a charge can reach it");
    d.tapAct(ACT_TOOL1);
    while (g.settings().gameplay.explosiveSize != 3) d.click(2);   // the biggest charge
    int before = g.tutorialSignals().chargesPlaced;
    for (int i = 0; i < 2; ++i) {
        g.lookAt(Vec3(col.x + 0.4f, 6.9f + 1.2f * i, col.z));
        d.frame(2);
        d.click(1);
    }
    std::printf("    %d charges on the yellow column\n", g.tutorialSignals().chargesPlaced - before);
    d.walkTo(Vec3(col.x + 2.0f, 6.0f, col.z - 26.0f), 1.0f);   // well clear: the block tips east
    d.seconds(0.5f);
    CHECK(d.stage() == Game::TutColumn, "the column stage waits for the collapse");
    d.tapAct(ACT_DETONATE);
    double t0 = d.simTime;
    bool ok = d.advancesTo(Game::TutHose, 30.0f);
    bs = g.sim()->destruction().structural().getGraph(pav);
    std::printf("    after %.1f s: failed %d / %d, topple %d, armed %d, %d topple / %d drop events\n", d.simTime - t0, bs ? bs->failedCount : -1,
                bs ? (int)bs->elements.size() : 0, bs ? (int)bs->toppleTriggered : 0, bs ? (int)bs->collapseArmed : 0,
                g.sim()->destruction().structural().stats().toppleEvents, g.sim()->destruction().structural().stats().dropEvents);
    CHECK(ok, "taking out the yellow column brings the block down -> hose stage");
}

void stageHose(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutHose));
    Game& g = d.g;
    Vec3 pool = g.tutorialTarget() - Vec3(0, 1.5f, 0);   // the basin centre at ground level
    d.tapAct(ACT_TOOL7);
    d.in.keyDown(1);
    d.seconds(1.0f);
    d.in.keyUp(1);
    d.frame(2);
    d.click(2);   // high pressure
    double t0 = d.simTime;
    d.in.keyDown(1);
    bool filled = d.waitFor(90.0f, [&] {
        g.lookAt(pool + Vec3(0, 1.0f, 2.0f));   // over the rim, into the far half
        return g.tutorialPoolDepth() >= 0.5f;
    });
    d.in.keyUp(1);
    d.frame(2);
    std::printf("    pool %.2f m deep after %.0f s of high pressure\n", g.tutorialPoolDepth(), d.simTime - t0);
    CHECK(filled, "the hose fills the pool past 0.45 m");
    d.seconds(1.0f);
    CHECK(d.stage() == Game::TutHose, "a full pool waits for the wall to be blown");
    // the red brick wall (+x side)
    d.walkTo(Vec3(pool.x + 6.8f, 6.0f, pool.z), 0.5f);
    d.tapAct(ACT_TOOL1);
    while (g.settings().gameplay.explosiveSize != 3) d.click(2);
    for (int i = -1; i <= 1; i += 2) {
        g.lookAt(Vec3(pool.x + 4.0f, 6.8f, pool.z + 1.6f * i));
        d.frame(2);
        d.click(1);
    }
    std::printf("    %d charges on the brick wall\n", (int)(g.tutorialSignals().chargesPlaced));
    d.walkTo(Vec3(pool.x + 20.0f, 6.0f, pool.z - 8.0f), 1.0f);
    d.tapAct(ACT_DETONATE);
    t0 = d.simTime;
    bool ok = d.advancesTo(Game::TutWeather, 60.0f);
    std::printf("    pool %.2f m after %.0f s\n", g.tutorialPoolDepth(), d.simTime - t0);
    CHECK(ok, "the wall blown, the pool drains -> weather stage");
}

void stageWeather(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutWeather));
    d.tapAct(ACT_STORM);
    d.seconds(0.5f);
    d.tapAct(ACT_CONSOLE);
    CHECK(d.g.consoleOpen(), "T opens the console");
    d.typeText("/sunshower");
    d.seconds(0.5f);
    CHECK(!d.g.consoleOpen() && d.g.tutorialSignals().weatherCommands > 0, "/sunshower ran");
    d.tapAct(ACT_OBJECTIVES);
    d.seconds(0.3f);
    d.tapAct(ACT_OBJECTIVES);
    d.seconds(0.3f);
    CHECK(d.stage() == Game::TutWeather, "still waits for the telemetry overlay");
    d.tapAct(ACT_DEBUG_OVERLAY);
    d.seconds(0.3f);
    d.tapAct(ACT_DEBUG_OVERLAY);
    CHECK(d.advancesTo(Game::TutFlight, 5.0f), "F2, T, /sunshower, J, F3 -> flight stage");
    d.tapAct(ACT_STORM);   // calm air for the flight
}

// An arcade pilot that only moves the mouse and the throttle keys.
struct Pilot {
    Driver& d;
    float sens;
    explicit Pilot(Driver& dr) : d(dr) {
        const Settings& s = d.g.settings();
        sens = 0.0022f * s.controls.sensitivity / 50.0f * (float)s.video.fov / 70.0f;
    }
    Plane& plane() { return d.g.planes()[d.g.flyingPlane()]; }
    void aim(const Vec3& dir) {
        Vec3 a = d.g.flightAimDir();
        float cy = std::atan2(a.x, a.z), cp = std::asin(std::clamp(a.y, -1.0f, 1.0f));
        Vec3 n = normalize(dir);
        float ty = std::atan2(n.x, n.z), tp = std::asin(std::clamp(n.y, -1.0f, 1.0f));
        float dy = ty - cy;
        while (dy > kPi) dy -= 2 * kPi;
        while (dy < -kPi) dy += 2 * kPi;
        float ySign = d.g.settings().controls.invertY ? 1.0f : -1.0f;
        // a player sweeps the mouse: at most ~35 deg/s of aim (the instructor banks into it)
        const float maxStep = 0.6f / 60.0f;
        d.in.mouseDX = -std::clamp(dy, -maxStep, maxStep) / sens;
        d.in.mouseDY = std::clamp(tp - cp, -maxStep, maxStep) / (ySign * sens);
    }
    void throttle(float want) {
        float t = plane().throttle;
        d.in.keyUp(d.key(ACT_THROTTLE_UP));
        d.in.keyUp(d.key(ACT_THROTTLE_DOWN));
        if (t < want - 0.02f) d.in.keyDown(d.key(ACT_THROTTLE_UP));
        else if (t > want + 0.02f) d.in.keyDown(d.key(ACT_THROTTLE_DOWN));
    }
    void bank(int dir) {   // +1 right (D), -1 left (A), 0 let go
        d.in.keyUp(d.key(ACT_ROLL_RIGHT));
        d.in.keyUp(d.key(ACT_ROLL_LEFT));
        if (dir > 0) d.in.keyDown(d.key(ACT_ROLL_RIGHT));
        if (dir < 0) d.in.keyDown(d.key(ACT_ROLL_LEFT));
    }
    void release() {
        bank(0);
        d.in.keyUp(d.key(ACT_THROTTLE_UP));
        d.in.keyUp(d.key(ACT_THROTTLE_DOWN));
        d.in.keyUp(d.key(ACT_WHEEL_BRAKE));
    }
};

void stageFlight(Driver& d) {
    std::printf("\n  [%s]\n", stageName(Game::TutFlight));
    Game& g = d.g;
    d.seconds(0.5f);
    d.walkTo(g.tutorialTarget(), 4.0f, 10.0f);
    d.tapAct(ACT_ENTER_EXIT);
    d.seconds(0.5f);
    CHECK(g.flyingPlane() >= 0, "boarded %s", g.flyingPlane() >= 0 ? g.aircraftTypes()[g.planes()[g.flyingPlane()].type].name.c_str() : "nothing");
    if (g.flyingPlane() < 0) return;
    Pilot P(d);
    const float ground = 6.0f;
    auto agl = [&] { const Plane& p = P.plane(); return p.fm.pos.y - g.sim()->terrain().height(p.fm.pos.x, p.fm.pos.z); };
    // the racetrack the rings sit on, flown on mouse aim alone as a first-timer would: climb out down
    // the runway, 650 m right-hand turns round the east and west apexes, back west out over the sea,
    // then round onto final for the same runway
    std::vector<Vec3> path;
    const float R = 650.0f;
    const Vec3 cE(200.0f, 0, 40.0f + R), cW(-200.0f, 0, 40.0f + R);
    for (float x = -150.0f; x < cE.x; x += 10.0f) path.push_back(Vec3(x, 15.0f + 25.0f * (x + 150.0f) / (cE.x + 150.0f), 40.0f));
    const int arcN = (int)(kPi * R / 10.0f);   // ~10 m apart, like the straights
    for (int i = 0; i <= arcN; ++i) {   // east: from heading +x round to heading -x (through ring 1 and ring 2)
        float th = -kPi * 0.5f + kPi * i / arcN;
        float y = th < 0 ? 40.0f + 40.0f * (th + kPi * 0.5f) / (kPi * 0.5f) : 80.0f + 5.0f * th / (kPi * 0.5f);
        path.push_back(Vec3(cE.x + R * std::cos(th), y, cE.z + R * std::sin(th)));
    }
    for (float x = cE.x - 10.0f; x > cW.x; x -= 10.0f) path.push_back(Vec3(x, 85.0f, cE.z + R));   // out over the sea
    // west: round to heading +x through ring 3, then down through 30 m a third of the way into the last
    // quarter - from there the instructor's flare (gear down) carries it onto the runway, ~1 km on
    for (int i = 0; i <= arcN; ++i) {
        float th = kPi * 0.5f + kPi * i / arcN;
        float q = (th - kPi) / (kPi * 0.5f);   // 0 at ring 3, 1 on the runway centreline
        float y = th < kPi ? 85.0f - 10.0f * (th - kPi * 0.5f) / (kPi * 0.5f) : (75.0f - 52.0f * q);
        path.push_back(Vec3(cW.x + R * std::cos(th), y, cW.z + R * std::sin(th)));
    }
    const int finalIdx = (int)path.size() - 1;
    int idx = 0;
    int phase = 0;   // 0 roll / lift-off, 1 the circuit, 4 final, 5 roll-out
    double t0 = d.simTime, lastPrint = -10;
    float maxSpeed = 0, maxDev = 0;
    bool crashed = false;
    float touchX = 1e9f, stopX = 1e9f;
    float closest[3] = {1e9f, 1e9f, 1e9f}, closestDy[3] = {0, 0, 0};
    bool gearSeen = false;
    while (d.simTime - t0 < 420.0) {
        if (g.flyingPlane() < 0) break;
        Plane& p = P.plane();
        Vec3 pos = p.fm.pos;
        float h = agl();
        float spd = length(p.fm.vel);
        maxSpeed = std::max(maxSpeed, spd);
        if (p.wreck) { crashed = true; std::printf("    the aircraft crashed at (%.0f %.0f %.0f)\n", pos.x, pos.y, pos.z); break; }
        int rings = g.tutorialRingsPassed();
        if (rings < 3) {
            Vec3 dr = g.tutorialRing(rings) - pos;
            float hd = std::hypot(dr.x, dr.z);
            if (hd < closest[rings]) { closest[rings] = hd; closestDy[rings] = dr.y; }
        }
        if (phase == 0) {
            // W held, the aim left on the horizon down the runway: the instructor rotates and climbs out
            P.throttle(1.0f);
            P.aim(Vec3(1.0f, p.fm.onGround() ? 0.0f : 0.14f, (40.0f - pos.z) * 0.004f));
            if (h > 12.0f) phase = 1;
        } else if (phase == 1) {
            // ~85 m/s round the circuit; after the last ring, slow down for the approach
            float vWant = rings >= 3 ? 55.0f : 72.0f;
            float thr = std::clamp(0.55f + (vWant - spd) * 0.08f, 0.0f, 1.0f);
            if (rings < 3 && path[idx].y - pos.y > 4.0f) thr = 1.0f;   // below the circuit: power for the climb
            P.throttle(thr);
            float best = 1e9f;
            int from = idx;
            for (int i = from; i < std::min(finalIdx + 1, from + 40); ++i) {
                float dd = std::hypot(path[i].x - pos.x, path[i].z - pos.z);
                if (dd < best) { best = dd; idx = i; }
            }
            maxDev = std::max(maxDev, best);
            // a point ~150 m on along the circuit (the rings sit on it), pulled back toward it across
            // the track and in height
            const Vec3& near = path[idx];
            Vec3 c = path[std::min(finalIdx, idx + 15)];
            c.x += (near.x - pos.x) * 1.5f;
            c.z += (near.z - pos.z) * 1.5f;
            if (rings < 3) c.y = std::max(c.y, near.y);   // no letting down before the last ring
            if (rings >= 3 && spd > 62.0f) c.y = std::max(c.y, pos.y);   // power off, level: slow to approach speed first
            c.y += (c.y - pos.y) * 1.0f;
            Vec3 to = c - pos;
            float hl = std::hypot(to.x, to.z);
            // never steeper than 8 degrees down - and only 3 while banked in the turn
            to.y = std::max(to.y, (std::fabs(p.fm.bankDeg()) > 25.0f ? -0.055f : -0.14f) * hl);
            P.aim(to);
            if (idx >= finalIdx - 1) phase = 4;
        } else if (phase == 4) {
            P.bank(0);   // final: a 6-degree slope to x = 100 on the centreline, power back
            const float xTd = 100.0f;
            float ahead = 100.0f;
            float gx = pos.x + ahead;
            float gy = ground + std::max(0.0f, xTd - gx) * 0.105f;
            float zc = 40.0f + (pos.z - 40.0f) * 0.3f;
            P.aim(Vec3(gx, gy, zc) - pos);   // the instructor flares once the gear is down
            P.throttle(std::clamp(0.3f + (56.0f - spd) * 0.08f, 0.0f, 0.45f));
            if (p.fm.onGround()) { phase = 5; touchX = pos.x; }
        } else if (phase == 5) {
            P.throttle(0.0f);
            P.aim(Vec3(1.0f, 0.0f, (40.0f - pos.z) * 0.01f));
            d.in.keyDown(d.key(ACT_WHEEL_BRAKE));
            if (spd < 2.0f) {
                stopX = pos.x;
                P.release();
                d.frame(30);
                d.tapAct(ACT_ENTER_EXIT);
                d.frame(10);
                break;
            }
        }
        if (rings >= 3 && p.gearDown && !gearSeen) {
            gearSeen = true;
            std::printf("    the instructor put the gear down at %.0f m above the ground, %.0f m/s (flaps step %d)\n", h, spd, p.flapStep);
        }
        static const bool verbose = std::getenv("TUT_VERBOSE") != nullptr;
        if (verbose && std::fmod(d.simTime - t0, 1.0) < 1.0 / 60.0) {
            Vec3 a = g.flightAimDir();
            std::printf("      t %5.1f ph %d pos (%5.0f %4.0f %5.0f) aim (%.2f %.2f %.2f) pitch %.1f bank %.1f hdg %.0f v %.0f gnd %d\n", d.simTime - t0, phase,
                        pos.x, pos.y, pos.z, a.x, a.y, a.z, p.fm.pitchDeg(), p.fm.bankDeg(), p.fm.heading(), spd, (int)p.fm.onGround());
        }
        if (d.simTime - lastPrint > 5.0) {
            lastPrint = d.simTime;
            std::printf("    t %5.1f  phase %d  rings %d  pos (%6.0f %5.0f %6.0f)  agl %5.1f  %5.1f m/s  throttle %.2f\n", d.simTime - t0, phase,
                        rings, pos.x, pos.y, pos.z, h, spd, p.throttle);
        }
        d.frame(1);
    }
    P.release();
    for (int i = 0; i < 3; ++i) std::printf("    ring %d: closest %.0f m across, %.0f m %s\n", i + 1, closest[i], std::fabs(closestDy[i]), closestDy[i] > 0 ? "below" : "above");
    std::printf("    top speed %.0f m/s, %.0f m off the circuit at most, %d rings, on foot %d\n", maxSpeed, maxDev, g.tutorialRingsPassed(),
                (int)(g.flyingPlane() < 0));
    CHECK(g.tutorialRingsPassed() == 3, "flew through the three rings in order");
    std::printf("    touched down at x %.0f, stopped at x %.0f (the runway: x -960 .. 960)\n", touchX, stopX);
    CHECK(gearSeen, "throttled back on the approach: gear and flaps came down by themselves");
    CHECK(!crashed && touchX > -960.0f && touchX < 960.0f && stopX < 1000.0f, "touched down on the runway and stopped, the aircraft intact");
    d.waitFor(3.0f, [&] { return g.tutorialFinished(); });
    CHECK(g.flyingPlane() < 0 && g.tutorialFinished(), "climbed out: the flight stage is done");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: tutorialtest <worldDir> [--from <stage>]\n"); return 2; }
    int from = 0;
    for (int i = 2; i + 1 < argc; ++i)
        if (!std::strcmp(argv[i], "--from")) from = std::atoi(argv[i + 1]);
    const fs::path root = fs::current_path();
    const fs::path scratch = fs::temp_directory_path() / ("tutorialtest_" + std::to_string((long)::getpid()));
    prepareScratch(root, scratch);
    fs::current_path(scratch);
    logInit("tutorialtest.log");
    std::string world = fs::absolute(root / argv[1]).string();
    const auto wall0 = std::chrono::steady_clock::now();

    std::printf("\n[1] the proving ground is hidden\n");
    {
        world::MapCatalog cat;
        cat.scan("maps", world, "world_save");
        bool listed = false;
        for (const auto& m : cat.maps()) listed = listed || m.id == "proving_ground";
        const world::MapInfo* pg = cat.find("proving_ground");
        std::printf("  %d maps to pick from; proving_ground %s, hidden %d\n", (int)cat.maps().size(), pg ? "found by id" : "MISSING",
                    pg ? (int)pg->hidden : -1);
        CHECK(pg && pg->dataAvailable, "maps/proving_ground exists and loads");
        CHECK(pg && pg->hidden && !listed, "not on the Map Select list");
        CHECK(cat.maps().size() >= 3, "the other maps are still listed");
    }

    std::printf("\n[2] profile.sav keeps tutorialCompleted\n");
    {
        PlayerProfile p;
        CHECK(!p.tutorialCompleted, "a new profile has not done the tutorial");
        p.tutorialCompleted = true;
        p.money = 4321;
        p.save("world_save/profile_rt.sav");
        PlayerProfile q;
        q.load("world_save/profile_rt.sav");
        CHECK(q.tutorialCompleted && q.money == 4321, "round trip");
        fs::remove("world_save/profile_rt.sav");
    }

    std::printf("\n[3] first launch\n");
    {
        Game g;
        g.setAutoTutorial(true);
        g.start(world, "tutorialtest_settings.ini");
        Driver d(g);
        bool ok = d.waitPlaying(900.0) && d.waitFor(10.0f, [&] { return g.activeMap().id == "proving_ground"; }) && d.waitPlaying(900.0);
        d.frame(5);
        std::printf("  state %d, map %s, stage %d (%s)\n", (int)g.state(), g.activeMap().id.c_str(), g.tutorialStage(), stageName(g.tutorialStage()));
        CHECK(ok && g.activeMap().id == "proving_ground", "the proving ground loads by itself on the first launch");
        CHECK(g.tutorialActive() && g.tutorialStage() == Game::TutMove, "the tutorial starts at stage 1");
        CHECK(g.settings().video.preset == 0, "on the Low preset");
        if (!ok || !g.tutorialActive()) { std::printf("\nFAILED (%d failures)\n", fails); return 1; }

        std::printf("\n[4] the stages\n");
        void (*stages[])(Driver&) = {stageMove, stageFly, stageC4, stageRocket, stageRifle, stageBall,
                                     stageCar, stageHammer, stageColumn, stageHose, stageWeather, stageFlight};
        if (from > 0) { g.debugTutorialStage(from); d.frame(2); }
        for (int s = from; s < Game::TutStageCount; ++s) {
            if (g.tutorialStage() != s) {
                std::printf("  FAIL: expected stage %d, at %d\n", s, g.tutorialStage());
                ++fails;
                break;
            }
            double t0 = d.simTime;
            stages[s](d);
            std::printf("    (%.0f s)\n", d.simTime - t0);
        }

        std::printf("\n[5] completion\n");
        bool banner = d.waitFor(4.0f, [&] { return g.tutorialFinished(); });
        CHECK(banner, "the completion banner is up");
        PlayerProfile disk;
        disk.load("world_save/profile.sav");
        CHECK(g.tutorialCompleted() && disk.tutorialCompleted, "tutorialCompleted saved in world_save/profile.sav");
        bool out = d.waitFor(9.0f, [&] { return !g.tutorialActive(); });
        std::printf("  state %d, mode %s\n", (int)g.state(), g.campaign().isSandbox() ? "sandbox" : "company");
        CHECK(out && g.state() == GameState::MapSelect && !g.campaign().isSandbox(), "on to the maps in Company mode");
    }

    std::printf("\n[6] second launch, replay and skip\n");
    {
        Game g;
        g.setAutoTutorial(true);
        g.start(world, "tutorialtest_settings.ini");
        Driver d(g);
        d.waitFor(900.0f, [&] { return g.state() != GameState::Loading; });
        d.frame(60);
        std::printf("  state %d, map %s\n", (int)g.state(), g.activeMap().id.c_str());
        CHECK(g.state() == GameState::MainMenu && !g.tutorialActive(), "a completed profile goes to the main menu");
        CHECK(d.clickRect("tutorial"), "Main Menu > Tutorial button");
        bool ok = d.waitPlaying(900.0) && d.waitFor(5.0f, [&] { return g.tutorialStage() == 0; });
        CHECK(ok && g.activeMap().id == "proving_ground" && g.tutorialActive(), "replay starts at stage 1 on the proving ground");
        // skip it from the pause menu
        d.tap(27);
        d.frame(3);
        CHECK(d.clickRect("p_skiptut"), "Pause > Skip Tutorial button");
        d.frame(3);
        CHECK(!g.tutorialActive() && g.state() == GameState::MapSelect, "skipped: on to the maps");
        // replay from the settings while on the proving ground: a rebuilt map, no water left
        d.tap(27);
        d.frame(3);
        d.waitFor(2.0f, [&] { return g.state() == GameState::MainMenu; });
        CHECK(d.clickRect("settings") && d.clickRect("tab3") && d.clickRect("g_tutorial"), "Settings > Gameplay > Replay Tutorial");
        ok = d.waitPlaying(900.0) && d.waitFor(5.0f, [&] { return g.tutorialStage() == 0; });
        CHECK(ok && g.tutorialActive(), "the settings button starts it too");
        d.frame(30);
        // Sandbox from the main menu never drops the player on the hidden map
        d.tap(27);
        d.frame(3);
        d.clickRect("p_menu");
        d.frame(3);
        d.waitFor(2.0f, [&] { return g.state() == GameState::MainMenu; });
        if (g.state() == GameState::MainMenu && d.clickRect("sandbox")) {
            d.waitPlaying(900.0);
            d.frame(5);
            std::printf("  Sandbox from the main menu after the tutorial: %s\n", g.activeMap().id.c_str());
            CHECK(g.activeMap().id != "proving_ground", "Sandbox does not open the hidden map");
        }
    }
    std::error_code ec;
    fs::current_path(root);
    fs::remove_all(scratch, ec);
    std::printf("\n%s (%d failures) in %.0f s\n", fails ? "FAILED" : "PASSED", fails,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count());
    return fails ? 1 : 0;
}
