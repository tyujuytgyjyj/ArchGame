// Arcade flight (Phase 11): the default Arcade + Mouse-Aim instructor must let a first-time
// player take off, fly level, turn onto a target, pull up and recover, and let go of the keys
// without ever stalling, spinning, oscillating or cartwheeling.
//   arcadeflighttest [aircraft dir]
// Every scenario drives the Pilot exactly like the game does (PilotInput from the mouse-aim
// direction, the throttle keys, A/D roll override; Realism::Arcade) on the full 6-DOF model.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "flight/FlightModel.h"
#include "flight/Pilot.h"

using namespace ag;
using namespace ag::flight;

static int fails = 0;
static bool verbose = std::getenv("AF_VERBOSE") != nullptr;
static void check(bool ok, const char* fmt, double v, const char* unit, double lo, double hi) {
    std::printf("    %-44s %9.2f %-5s (ok %.3g..%.3g) %s\n", fmt, v, unit, lo, hi, ok ? "ok" : "FAIL");
    if (!ok) ++fails;
}
static void range(const char* what, double v, const char* unit, double lo, double hi) { check(v >= lo && v <= hi, what, v, unit, lo, hi); }

static GroundHit flatGround(float, float) {
    GroundHit g;
    g.hit = true;
    g.y = 0;
    g.friction = 1.0f;
    g.rolling = 0.02f;
    return g;
}
static float wrap180(float a) {
    while (a > 180) a -= 360;
    while (a < -180) a += 360;
    return a;
}
static Vec3 dirFrom(float headingDeg, float pitchDeg) {
    // heading 0 = north (-z), 90 = east (+x), like FlightModel::heading()
    float h = headingDeg * kDeg2Rad, p = pitchDeg * kDeg2Rad;
    return Vec3(std::sin(h) * std::cos(p), std::sin(p), -std::cos(h) * std::cos(p));
}

struct Run {
    FlightModel fm;
    Pilot pilot;
    PilotInput in;
    float t = 0;
    float maxAlpha = 0, maxYawRate = 0, minIas = 1e9f;
    bool spun = false;
    float aStall = 0.25f;
    int aimSyncs = 0;
    void step(float dt) {
        in.agl = fm.wheelHeight(flatGround);   // the game passes the radar altitude
        Controls c = pilot.fly(fm, in, Realism::Arcade, dt);
        // the game re-centres the aim on the flight path when the instructor asks (after a roll key)
        if (pilot.arc.syncAim) { Vec3 v = fm.vel; aimSyncs++; in.aimDir = normalize(Vec3(v.x, 0, v.z)); }
        fm.step(dt, c, flatGround);
        t += dt;
        if (!fm.onGround()) {
            maxAlpha = std::max(maxAlpha, fm.alpha);
            maxYawRate = std::max(maxYawRate, std::fabs(fm.yawRate()));
            minIas = std::min(minIas, fm.ias());
            // a spin: stalled and rotating fast about the vertical
            if (fm.alpha > aStall && std::fabs(fm.rot.rotate(fm.omega).y) > 1.2f) spun = true;
        }
    }
};

static void startAir(Run& r, const AircraftDef& d, float alt, float iasKmh, float headingDeg) {
    // init(yaw) points the nose at (sin yaw, 0, cos yaw); heading 0 is north (-z)
    r.fm.init(&d, Vec3(0, alt, 0), kPi - headingDeg * kDeg2Rad, false, 0);
    float tas = iasKmh / 3.6f / std::sqrt(isa(alt).rho / kRho0);
    r.fm.vel = r.fm.forward() * tas;
    r.fm.gear = 0;
    r.in = PilotInput();
    r.in.mouseAim = true;
    r.in.gearDown = false;
    r.in.throttle = 0.85f;
    r.in.aimDir = dirFrom(headingDeg, 0);
    r.pilot.reset();
    r.t = 0;
    for (int i = 0; i < 6 * 120; ++i) r.step(1 / 120.0f);   // settle: the instructor holds the horizon
    r.maxAlpha = r.maxYawRate = 0;
    r.minIas = 1e9f;
    r.spun = false;
}

struct Spec {
    const char* file;
    float cruiseIas;        // km/h
    float runway;           // m available for the takeoff roll
    float throttleMax;      // the throttle the player reaches by holding W
    float turn90, turn160;  // s: a fighter turns 90 deg in under 22 s; a 140 t bomber needs longer
};

static void testAircraft(const std::string& dir, const Spec& S) {
    AircraftDef d;
    std::string err;
    if (!d.load(dir + "/" + S.file, err)) { std::printf("FAILED to load %s: %s\n", S.file, err.c_str()); ++fails; return; }
    const float dt = 1 / 120.0f;
    const float aStall = d.fbw ? d.fbwAlphaMax * kDeg2Rad : Pilot::stallAlpha(d);
    {
        FlightModel tmp;
        tmp.init(&d, Vec3(0, 0, 0), 0, true, 0);
        std::printf("\n=== %s (stall AoA %.1f deg, Vs %.0f km/h clean at sea level)\n", d.name.c_str(), aStall / kDeg2Rad, Pilot::stallSpeed(tmp) * 3.6f);
    }

    // ---- 1. takeoff: hold W (throttle up), mouse untouched (aim stays on the horizon ahead)
    {
        Run r;
        r.aStall = aStall;
        r.fm.init(&d, Vec3(0, 0, 0), kPi, true, 0);
        r.in = PilotInput();
        r.in.mouseAim = true;
        r.in.throttle = 0;
        r.in.flaps = 0.5f;
        r.in.aimDir = dirFrom(0, 0);
        r.pilot.reset();
        for (int i = 0; i < 120; ++i) r.step(dt);   // settle on the gear
        Vec3 start = r.fm.pos;
        float liftDist = -1, tLift = -1, maxBank = 0, maxPitch = -90, minPitchAir = 90, maxHdgDev = 0, t100 = -1, maxSink = 0;
        bool scraped = false;
        for (int i = 0; i < 90 * 120; ++i) {
            r.in.throttle = std::min(S.throttleMax, r.in.throttle + 0.75f * dt);   // W held
            float h = r.fm.wheelHeight(flatGround);
            if (tLift < 0 && !r.fm.onGround() && h > 1.0f) {
                tLift = r.t;
                liftDist = std::hypot(r.fm.pos.x - start.x, r.fm.pos.z - start.z);
                // the game lifts the aim to an 8 degree climb-out at lift-off (mouse untouched)
                Vec3 a = r.in.aimDir;
                float hz = std::sqrt(a.x * a.x + a.z * a.z);
                if (std::asin(a.y) < 8 * kDeg2Rad && hz > 1e-3f) r.in.aimDir = normalize(Vec3(a.x / hz * std::cos(8 * kDeg2Rad), std::sin(8 * kDeg2Rad), a.z / hz * std::cos(8 * kDeg2Rad)));
            }
            if (tLift > 0 && h > 15 && r.in.gearDown) r.in.gearDown = false;   // the game raises the gear for you in arcade
            maxBank = std::max(maxBank, std::fabs(r.fm.bankDeg()));
            if (h < 3.0f) maxPitch = std::max(maxPitch, r.fm.pitchDeg());   // tail strike: only near the runway
            if (tLift > 0 && r.t - tLift < 10) maxSink = std::max(maxSink, -r.fm.vel.y);
            maxHdgDev = std::max(maxHdgDev, std::fabs(wrap180(r.fm.heading())));
            if (r.fm.lastImpact() > 4.0f) scraped = true;
            r.step(dt);
            if (tLift > 0) minPitchAir = std::min(minPitchAir, r.fm.pitchDeg());
            if (t100 < 0 && r.fm.pos.y > 100) t100 = r.t;
            if (verbose && (i % 120 == 0 || (tLift > 0 && i % 30 == 0)))
                std::printf("      to t %.0f ias %.0f h %.1f pitch %.1f bank %.1f hdg %.1f beta %.1f thr %.2f gnd %d yaw %.2f\n", r.t, r.fm.ias() * 3.6f, h, r.fm.pitchDeg(), r.fm.bankDeg(),
                            wrap180(r.fm.heading()), r.fm.beta / kDeg2Rad, r.in.throttle, (int)r.fm.onGround(), r.fm.rud);
            if (t100 > 0 && r.t > t100 + 5) break;
        }
        int broken = 0;
        for (bool b : r.fm.gearBroken) broken += b;
        std::printf("  takeoff (W held, mouse untouched): lift-off after %.0f m / %.1f s, 100 m after %.1f s\n", liftDist, tLift, t100);
        check(liftDist > 0 && liftDist <= S.runway, "lifts off within the runway", liftDist, "m", 1, S.runway);
        check(t100 > 0 && t100 < 60, "climbs through 100 m by itself", t100, "s", 0, 60);
        range("max bank on the roll / climb-out", maxBank, "deg", 0, 8);
        range("max pitch below 3 m (no over-rotation / tail strike)", maxPitch, "deg", -5, 16);
        range("heading wander on the runway", maxHdgDev, "deg", 0, 4);
        range("sink after lift-off (no settling back)", maxSink, "m/s", 0, 1.5);
        check(!scraped && broken == 0 && !r.fm.destroyed, "no scrape / broken gear / crash", (double)(broken + scraped), "", 0, 0);
        check(!r.spun && r.maxAlpha < aStall, "never near the stall", r.maxAlpha / kDeg2Rad, "deg", 0, aStall / kDeg2Rad);
    }

    // ---- 2. level flight hands off for 30 s
    {
        Run r;
        r.aStall = aStall;
        startAir(r, d, 800, S.cruiseIas, 0);
        float h0 = r.fm.pos.y, maxDev = 0, bankRms = 0, pitchRateRms = 0;
        int n = 0;
        for (int i = 0; i < 30 * 120; ++i) {
            r.step(dt);
            maxDev = std::max(maxDev, std::fabs(r.fm.pos.y - h0));
            bankRms += r.fm.bankDeg() * r.fm.bankDeg();
            pitchRateRms += std::pow(r.fm.pitchRate() / kDeg2Rad, 2);
            ++n;
        }
        std::printf("  level flight, hands off 30 s:\n");
        range("altitude drift", maxDev, "m", 0, 15);
        range("bank RMS", std::sqrt(bankRms / n), "deg", 0, 1.5);
        range("pitch-rate RMS (porpoising)", std::sqrt(pitchRateRms / n), "deg/s", 0, 0.8);
    }

    // ---- 3. coordinated turns onto a target heading at constant height: 90 and 160 deg
    for (float turn : {90.0f, -160.0f}) {
        Run r;
        r.aStall = aStall;
        startAir(r, d, 1200, S.cruiseIas, 0);
        r.in.aimDir = dirFrom(turn, 0);
        float h0 = r.fm.pos.y, tIn = -1, overshoot = 0, maxBeta = 0, minAlt = 1e9f, maxAlt = -1e9f;
        int crossings = 0;
        float lastErr = wrap180(turn - r.fm.heading());
        for (int i = 0; i < 45 * 120; ++i) {
            r.step(dt);
            float err = wrap180(turn - r.fm.heading());
            if (tIn < 0 && std::fabs(err) < 5) tIn = r.t;
            if (tIn > 0) overshoot = std::max(overshoot, err * (turn > 0 ? -1.0f : 1.0f));
            // a swing through the heading counts once it is visible (1.5 deg past it, the other way)
            if (std::fabs(err) > 1.5f && std::fabs(err) < 30 && (err > 0) != (lastErr > 0)) { ++crossings; lastErr = err; }
            if (std::fabs(err) > 1.5f) lastErr = err;
            maxBeta = std::max(maxBeta, std::fabs(r.fm.beta) / kDeg2Rad);
            minAlt = std::min(minAlt, r.fm.pos.y);
            maxAlt = std::max(maxAlt, r.fm.pos.y);
            if (verbose && i % 60 == 0)
                std::printf("      turn t %.1f hdg %.0f err %+.0f bank %+.0f alt %.0f beta %.1f alpha %.1f nCmd %.2f G %.2f vs %.1f\n", r.t, r.fm.heading(), err, r.fm.bankDeg(),
                            r.fm.pos.y, r.fm.beta / kDeg2Rad, r.fm.alpha / kDeg2Rad, r.pilot.arc.nCmd, r.fm.gLoad, r.fm.vel.y);
        }
        float finalErr = std::fabs(wrap180(turn - r.fm.heading()));
        std::printf("  %+.0f deg turn onto the aim point: on heading after %.1f s\n", turn, tIn);
        float tMax = std::fabs(turn) > 120 ? S.turn160 : S.turn90;
        check(tIn > 0 && tIn < tMax, "reaches the heading", tIn, "s", 0, tMax);
        range("overshoot", overshoot, "deg", 0, 6);
        range("heading crossings (oscillation)", crossings, "", 0, 1);
        range("final heading error", finalErr, "deg", 0, 2);
        range("max sideslip (coordinated)", maxBeta, "deg", 0, 4);
        range("height lost", h0 - minAlt, "m", -1000, 30);
        range("height gained", maxAlt - h0, "m", -1000, 60);
        check(!r.spun && r.maxAlpha < aStall * 0.95f, "no stall / spin", r.maxAlpha / kDeg2Rad, "deg", 0, aStall / kDeg2Rad * 0.95);
    }

    // ---- 4. aim straight up at cruise, throttle back (the classic stall-spin), then aim at the horizon
    {
        Run r;
        r.aStall = aStall;
        startAir(r, d, 1500, S.cruiseIas, 0);
        r.in.throttle = 0.3f;
        r.in.aimDir = dirFrom(0, 80);
        for (int i = 0; i < 20 * 120; ++i) r.step(dt);
        float alphaUp = r.maxAlpha, iasLow = r.minIas;
        bool spunUp = r.spun;
        r.in.aimDir = dirFrom(0, 0);
        r.in.throttle = 0.85f;
        float tLevel = -1, t0 = r.t;
        for (int i = 0; i < 40 * 120; ++i) {
            r.step(dt);
            if (verbose && i % 60 == 0)
                std::printf("      up t %.1f pitch %+.0f bank %+.0f ias %.0f alpha %.1f alt %.0f n %.2f path %.0f\n", r.t - t0, r.fm.pitchDeg(), r.fm.bankDeg(), r.fm.ias() * 3.6f,
                            r.fm.alpha / kDeg2Rad, r.fm.pos.y, r.pilot.arc.nCmd, r.pilot.arc.pathErr);
            float gamma = std::asin(std::clamp(r.fm.vel.y / std::max(r.fm.tas(), 1.0f), -1.0f, 1.0f)) / kDeg2Rad;
            if (tLevel < 0 && std::fabs(gamma) < 5 && std::fabs(r.fm.bankDeg()) < 10 && r.fm.ias() > 0.5f * S.cruiseIas / 3.6f) tLevel = r.t - t0;
        }
        std::printf("  aim straight up with the throttle back, then the horizon: lowest %.0f km/h, level flight path after %.1f s\n", iasLow * 3.6f, tLevel);
        check(!spunUp && alphaUp < aStall * 1.02f, "no stall / spin pulling up", alphaUp / kDeg2Rad, "deg", 0, aStall / kDeg2Rad * 1.02);
        check(!r.spun && r.maxYawRate < 50 * kDeg2Rad, "no spin on the recovery (yaw rate)", r.maxYawRate / kDeg2Rad, "deg/s", 0, 50);
        check(tLevel > 0 && tLevel < 30, "recovers to level flight", tLevel, "s", 0, 30);
        check(r.fm.pos.y > 300, "altitude after the recovery", r.fm.pos.y, "m", 300, 1e5);
    }

    // ---- 5. slow flight: throttle idle, aim 20 deg up and hold it: the anti-stall gives way
    {
        Run r;
        r.aStall = aStall;
        startAir(r, d, 1500, S.cruiseIas * 0.7f, 0);
        r.in.throttle = 0.0f;
        r.in.aimDir = dirFrom(0, 20);
        for (int i = 0; i < 40 * 120; ++i) r.step(dt);
        std::printf("  idle power, nose held 20 deg up for 40 s: lowest %.0f km/h, max AoA %.1f deg\n", r.minIas * 3.6f, r.maxAlpha / kDeg2Rad);
        check(!r.spun && r.maxAlpha < aStall * 1.0f, "never stalls", r.maxAlpha / kDeg2Rad, "deg", 0, aStall / kDeg2Rad);
        range("bank wander while slow", std::fabs(r.fm.bankDeg()), "deg", 0, 10);
    }

    // ---- 6. A held until the bank reaches 60 deg (a player banking into a turn), release: the
    //         game slaves the aim to the flight path while a roll key is held, so on release the
    //         wings level and the new heading is kept
    {
        Run r;
        r.aStall = aStall;
        startAir(r, d, 1200, S.cruiseIas, 0);
        float maxBank = 0, tHold = 0;
        while (std::fabs(r.fm.bankDeg()) < 60 && tHold < 4) {
            r.in.roll = -1;
            Vec3 v = r.fm.vel;
            r.in.aimDir = normalize(Vec3(v.x, 0, v.z));   // what the game does while A / D is held
            r.step(dt);
            tHold += dt;
        }
        r.in.roll = 0;
        Vec3 v = r.fm.vel;
        float hdgRelease = r.fm.heading(), tRel = r.t;
        r.in.aimDir = normalize(Vec3(v.x, 0, v.z));
        float tLevel = -1, overshoot = 0, sign = r.fm.bankDeg() > 0 ? 1.0f : -1.0f, h0 = r.fm.pos.y, dh = 0;
        for (int i = 0; i < 12 * 120; ++i) {
            r.step(dt);
            maxBank = std::max(maxBank, std::fabs(r.fm.bankDeg()));
            dh = std::max(dh, std::fabs(r.fm.pos.y - h0));
            if (verbose && i % 30 == 0)
                std::printf("      rel t %.2f bank %+.0f p %+.0f pitch %+.0f alt %.0f ail %+.2f bankCmd %+.0f n %.2f G %.2f\n", r.t - tRel, r.fm.bankDeg(),
                            r.fm.rollRate() / kDeg2Rad, r.fm.pitchDeg(), r.fm.pos.y, r.fm.ail, r.pilot.arc.bankCmd, r.pilot.arc.nCmd, r.fm.gLoad);
            if (tLevel < 0 && std::fabs(r.fm.bankDeg()) < 3) tLevel = r.t - tRel;
            if (tLevel > 0) overshoot = std::max(overshoot, -sign * r.fm.bankDeg());
        }
        std::printf("  bank key until 60 deg (%.1f s), release: wings level %.1f s after release (max bank %.0f deg)\n", tHold, tLevel, maxBank);
        check(tHold < 3, "the key banks the aircraft", tHold, "s", 0, 3);
        range("no over-banking (max bank after release)", maxBank, "deg", 0, 75);
        check(tLevel > 0 && tLevel < 4, "self-levels", tLevel, "s", 0, 4);
        range("roll overshoot past level", overshoot, "deg", 0, 6);
        range("height change while levelling", dh, "m", 0, 40);
        range("heading kept after release", std::fabs(wrap180(r.fm.heading() - hdgRelease)), "deg", 0, 25);
    }

    // ---- 7. landing: gear and flaps down, throttle back, the mouse pointed 5 deg below the
    //         horizon (straight at the runway) and left there: the instructor flares by itself
    {
        Run r;
        r.aStall = aStall;
        float vApp = 0;
        {
            FlightModel tmp;
            tmp.init(&d, Vec3(0, 0, 0), 0, true, 0);
            tmp.flaps = 1;
            vApp = Pilot::stallSpeed(tmp) * 1.35f * 3.6f;
        }
        startAir(r, d, 150, vApp, 0);
        r.in.gearDown = true;
        r.fm.gear = 1;
        r.in.flaps = 1;
        r.fm.flaps = 1;
        r.in.throttle = d.engines.empty() || d.engines[0].type == Engine::Type::Piston ? 0.25f : 0.35f;
        r.in.aimDir = dirFrom(0, -5);
        float sink = 0, bounce = 0, tDown = -1, maxBank = 0;
        bool down = false;
        for (int i = 0; i < 90 * 120; ++i) {
            r.step(dt);
            float h = r.fm.wheelHeight(flatGround);
            maxBank = std::max(maxBank, std::fabs(r.fm.bankDeg()));
            if (!down && r.fm.onGround()) { down = true; sink = std::max(r.fm.lastImpact(), -r.fm.vel.y); tDown = r.t; }
            if (down) {
                bounce = std::max(bounce, h);
                r.in.throttle = 0;
                r.in.brake = 1;
                if (r.t - tDown > 6) break;
            }
            if (verbose && (i % 120 == 0 || (h < 12 && i % 24 == 0)))
                std::printf("      land t %.1f h %.1f ias %.0f vs %.1f pitch %.1f alpha %.1f flare %d gnd %d n %.2f G %.2f path %.1f elev %.2f bank %.1f\n", r.t, h, r.fm.ias() * 3.6f, r.fm.vel.y, r.fm.pitchDeg(),
                            r.fm.alpha / kDeg2Rad, (int)r.pilot.arc.flaring, (int)r.fm.onGround(), r.pilot.arc.nCmd, r.fm.gLoad, r.pilot.arc.pathErr, r.fm.elev, r.fm.bankDeg());
        }
        int broken = 0;
        for (bool b : r.fm.gearBroken) broken += b;
        std::printf("  landing, mouse held 5 deg down at %.0f km/h: touchdown sink %.2f m/s\n", vApp, sink);
        check(down, "touches down", down ? 1 : 0, "", 1, 1);
        range("sink rate at touchdown (auto-flare)", sink, "m/s", 0, 2.5);
        range("bounce after touchdown", bounce, "m", 0, 1.0);
        range("max bank on the approach", maxBank, "deg", 0, 5);
        check(broken == 0 && !r.fm.destroyed, "gear intact", broken, "", 0, 0);
    }
}

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "data/aircraft";
    std::vector<Spec> specs = {
        {"p51d.acf", 420, 900, 1.0f, 22, 32},
        {"f16c.acf", 650, 1500, 1.0f, 22, 32},
        {"b52h.acf", 500, 2600, 1.0f, 32, 50},
    };
    const char* only = std::getenv("AF_ONLY");
    for (const Spec& s : specs)
        if (!only || std::string(s.file).find(only) != std::string::npos) testAircraft(dir, s);
    std::printf(fails ? "\nFAILED (%d)\n" : "\nPASSED\n", fails);
    return fails ? 1 : 0;
}
