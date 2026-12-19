// Headless flight-model tests: every aircraft in data/aircraft is flown by simple autopilots
// through takeoff, climb, level speed, stall, sustained turn, energy loss, high-speed dive,
// landing and (piston fighter) spin + recovery. Prints the numbers next to reference values.
//   flighttest [aircraft dir]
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
static bool verbose = std::getenv("FT_VERBOSE") != nullptr;
static void verdict(bool ok, const char* fmt, double v, const char* unit, double lo, double hi) {
    std::printf(v < 10 ? "    %-34s %9.2f %-6s (ref %.3g..%.3g) %s\n" : "    %-34s %9.1f %-6s (ref %.4g..%.4g) %s\n", fmt, v, unit, lo, hi,
                ok ? "ok" : "OUT OF RANGE");
    if (!ok) ++fails;
}
static void check(const char* what, double v, const char* unit, double lo, double hi) { verdict(v >= lo && v <= hi, what, v, unit, lo, hi); }

static GroundHit flatGround(float, float) {
    GroundHit g;
    g.hit = true;
    g.y = 0;
    g.friction = 1.0f;
    g.rolling = 0.02f;
    return g;
}

struct Ref {
    std::string file;
    float takeoffRoll[2], liftoff[2], climb[2], vmaxSL[2], vmaxAlt[2], altForVmax, stallClean[2], stallLanding[2];
    float turnTime[2], turnSpeed, energyG, energyFrom, diveMach[2], landingRoll[2], climbIas, cruiseIas, throttleTO, flapsTO;
    bool spin;
    float diveThrottle;
};

// ---------------------------------------------------------------- helpers --
struct Sim {
    FlightModel fm;
    Pilot pilot;
    PilotInput in;
    float t = 0;
    float iInt = 0, aInt = 0;
    float aLim = 0.25f;   // AoA the autopilot will not exceed (set per aircraft)
    void step(float dt) {
        in.mouseAim = false;
        Controls c = pilot.fly(fm, in, Realism::Simulator, dt);
        fm.step(dt, c, flatGround);
        t += dt;
    }
    float pdeg() const { return fm.pitchDeg(); }
    // pitch towards a flight-path angle (deg) with rate damping and an integrator
    void holdGamma(float gammaDeg, float dt) {
        float V = std::max(fm.tas(), 10.0f);
        float gamma = std::asin(std::clamp(fm.vel.y / V, -1.0f, 1.0f)) / kDeg2Rad;
        float q = fm.pitchRate();
        float err = gammaDeg - gamma;
        float gq = std::clamp(9000.0f / std::max(0.5f * isa(fm.pos.y).rho * V * V, 500.0f), 0.25f, 3.0f);
        if (fm.def()->fbw) {
            // the FBW already integrates G: command G directly (outer flight-path loop)
            float c = std::cos(fm.bankDeg() * kDeg2Rad);
            float nz = std::cos(gamma * kDeg2Rad) / std::max(c, 0.15f) + 0.1f * err;
            const AircraftDef& D = *fm.def();
            in.pitch = std::clamp(nz >= 1 ? (nz - 1) / (D.gLimit - 1) : (nz - 1) / (1 - D.gLimitNeg), -1.0f, 1.0f);
            return;
        }
        iInt = std::clamp(iInt + err * dt * 0.02f * gq, -0.8f, 0.8f);
        in.pitch = std::clamp((0.05f * err - 0.5f * q) * gq + iInt, -1.0f, 1.0f);
        if (fm.alpha > aLim && !fm.def()->fbw) { in.pitch = std::min(in.pitch, (aLim - fm.alpha) * 3.0f * gq); iInt = std::min(iInt, in.pitch); }
    }
    // hold a load factor: FBW stick commands G directly; otherwise an integrator on G with pitch-rate damping
    void holdG(float g, float dt) {
        const AircraftDef& D = *fm.def();
        if (D.fbw) { in.pitch = std::clamp((g - 1.0f) / (D.gLimit - 1.0f), -1.0f, 1.0f); return; }
        float V = std::max(fm.tas(), 10.0f);
        float gq = std::clamp(9000.0f / std::max(0.5f * isa(fm.pos.y).rho * V * V, 500.0f), 0.25f, 3.0f);
        iInt = std::clamp(iInt + (g - fm.gLoad) * dt * 0.2f * gq, -1.0f, 1.0f);
        in.pitch = std::clamp(iInt + 0.1f * (g - fm.gLoad) * gq - 0.3f * pitchRateDamp() * gq, -1.0f, 1.0f);
        if (fm.alpha > aLim) { in.pitch = std::min(in.pitch, (aLim - fm.alpha) * 3.0f * gq); iInt = std::min(iInt, in.pitch); }
    }
    float pitchRateDamp() const { return fm.pitchRate(); }
    void holdAlt(float h, float dt) { holdGamma(std::clamp((h - fm.pos.y) * 0.3f - 0.0f, -12.0f, 12.0f) * 0.6f, dt); }
    void holdBank(float bankDeg) {
        float p = fm.rollRate();
        if (fm.def()->fbw) in.roll = std::clamp(0.012f * (bankDeg - fm.bankDeg()), -1.0f, 1.0f);   // FBW stick = roll-rate command
        else in.roll = std::clamp(0.05f * (bankDeg - fm.bankDeg()) - 0.4f * p, -1.0f, 1.0f);
    }
    void holdHeading(float hdg) {
        float e = hdg - fm.heading();
        while (e > 180) e -= 360;
        while (e < -180) e += 360;
        in.yaw = std::clamp(0.08f * e - 0.6f * fm.yawRate(), -1.0f, 1.0f);
    }
};

static void startAir(Sim& s, const AircraftDef& d, float alt, float iasKmh, bool landingConfig = false) {
    s.fm.init(&d, Vec3(0, alt, 0), 0, false, 0);
    // convert IAS to TAS roughly
    float tas = iasKmh / 3.6f / std::sqrt(isa(alt).rho / kRho0);
    s.fm.vel = s.fm.forward() * tas;
    s.fm.gear = landingConfig ? 1.0f : 0.0f;
    s.fm.flaps = landingConfig ? 1.0f : 0.0f;
    s.in = PilotInput();
    s.in.gearDown = landingConfig;
    s.in.flaps = landingConfig ? 1.0f : 0.0f;
    s.in.throttle = landingConfig ? 0.6f : 0.8f;
    s.in.mouseAim = false;
    s.t = 0;
    s.iInt = 0;
    s.pilot.reset();
    // settle on level flight
    for (int i = 0; i < 600; ++i) { s.holdAlt(alt, 1 / 120.0f); s.step(1 / 120.0f); }
}

// ------------------------------------------------------------------ tests --
static void testAircraft(const std::string& dir, const Ref& R) {
    AircraftDef d;
    std::string err;
    if (!d.load(dir + "/" + R.file, err)) { std::printf("FAILED to load %s: %s\n", R.file.c_str(), err.c_str()); ++fails; return; }
    float m0 = d.massEmpty + d.fuelStart;
    for (auto& b : d.bombs) m0 += b.count * b.mass;
    std::printf("\n=== %s (%.0f kg, wing %.1f m2, span %.1f m, stall AoA %.1f deg)\n", d.name.c_str(), m0, d.wingArea, d.span,
                Pilot::stallAlpha(d) / kDeg2Rad);
    const float dt = 1 / 120.0f;
    Sim s;
    s.aLim = Pilot::stallAlpha(d) * 0.8f;
    if (d.fbw) s.aLim = (d.fbwAlphaMax - 6.0f) * kDeg2Rad;
    // ---- takeoff
    {
        s.fm.init(&d, Vec3(0, 0, 0), 0, true, 0);
        s.in = PilotInput();
        s.in.mouseAim = false;
        s.in.flaps = R.flapsTO;
        s.in.throttle = R.throttleTO;
        Vec3 p0 = s.fm.pos;
        float liftIas = 0, roll = 0;
        bool airborne = false;
        float vr = R.liftoff[0] / 3.6f * 0.92f;
        for (int i = 0; i < 120 * 120 && !airborne; ++i) {
            s.holdHeading(180);
            float ias = s.fm.ias();
            if (ias < vr) s.in.pitch = d.fbw ? 0.0f : (ias > vr * 0.5f && d.gear.back().pos.z < 0 ? -0.15f : 0.0f);   // tail up
            else {
                // rotate to ~70 % of the stall AoA and let it fly off
                float aT = s.aLim * 0.85f;
                s.in.pitch = std::clamp(0.25f + (aT - s.fm.alpha) * 4.0f - 0.6f * s.fm.pitchRate(), -0.6f, 1.0f);
            }
            s.step(dt);
            if (!s.fm.onGround() && s.fm.pos.y > p0.y + 0.6f) { airborne = true; liftIas = ias; roll = std::hypot(s.fm.pos.x - p0.x, s.fm.pos.z - p0.z); }
        }
        if (!airborne) { std::printf("    takeoff: did not lift off (ias %.0f km/h after %.0f s)\n", s.fm.ias() * 3.6f, s.t); ++fails; }
        else {
            check("takeoff ground roll", roll, "m", R.takeoffRoll[0], R.takeoffRoll[1]);
            check("lift-off speed (IAS)", liftIas * 3.6f, "km/h", R.liftoff[0], R.liftoff[1]);
        }
        // climb out, clean up, measure climb rate between 500 and 1500 m
        s.in.throttle = 1.0f;
        float t500 = -1, t1500 = -1, e500 = 0, e1500 = 0;
        float gammaT = 5.0f;
        for (int i = 0; i < 600 * 120 && t1500 < 0; ++i) {
            s.holdHeading(180);
            float iasErr = s.fm.ias() * 3.6f - R.climbIas;
            float V = std::max(s.fm.tas(), 1.0f);
            float gamma = std::asin(std::clamp(s.fm.vel.y / V, -1.0f, 1.0f)) / kDeg2Rad;
            float gMin = s.fm.pos.y < 150 ? 3.0f : 0.0f;   // never trade height for speed right after lift-off
            gammaT = std::clamp(gammaT + iasErr * dt * 0.03f, gMin, d.fbw ? 40.0f : 25.0f);
            s.holdGamma(gammaT, dt);
            s.holdBank(0);
            if (s.fm.pos.y > 25) { s.in.gearDown = false; s.in.flaps = 0; }
            s.step(dt);
            if (verbose && i % 600 == 0)
                std::printf("      climb t %.0f alt %.0f ias %.0f gamma %.1f pitch cmd %.2f thrust %.0f alpha %.1f bank %.1f hdg %.0f\n", s.t, s.fm.pos.y,
                            s.fm.ias() * 3.6f, gamma, s.in.pitch, s.fm.thrust, s.fm.alpha / kDeg2Rad, s.fm.bankDeg(), s.fm.heading());
            // measured once the climb speed is established (no zoom from excess speed)
            float eh = s.fm.pos.y + s.fm.tas() * s.fm.tas() / (2 * kG);   // energy height
            if (t500 < 0 && s.fm.pos.y > 1000 && std::fabs(iasErr) < 25) { t500 = s.t; e500 = eh; }
            if (t500 > 0 && t1500 < 0 && s.fm.pos.y > 2500 && s.t - t500 > 8) { t1500 = s.t; e1500 = eh; }
            if (s.fm.destroyed) break;
        }
        float h0c = 0;
        (void)h0c;
        // specific excess power (energy-height rate): a climb that cannot be faked by zooming
        if (t1500 > 0) check("climb rate 1000-2500 m+ (military)", (e1500 - e500) / (t1500 - t500), "m/s", R.climb[0], R.climb[1]);
        else { std::printf("    climb: did not reach 2500 m at the climb speed\n"); ++fails; }
    }
    // ---- top speed (sea level, altitude)
    auto vmax = [&](float alt, float thr) {
        startAir(s, d, alt, R.cruiseIas);
        s.in.throttle = thr;
        float last = 0;
        for (int i = 0; i < 240 * 120; ++i) {
            s.holdAlt(alt, dt);
            s.holdBank(0);
            s.step(dt);
            if (i % (10 * 120) == 0) {
                if (std::fabs(s.fm.tas() - last) < 0.3f && i > 60 * 120) break;
                last = s.fm.tas();
            }
        }
        return s.fm.tas() * 3.6f;
    };
    float thrMax = d.engines.empty() ? 1.0f : (d.engines[0].thrustAB > 0 ? 1.1f : (d.engines[0].type == Engine::Type::Piston ? 1.1f : 1.0f));
    check("top speed at 300 m (TAS, max power)", vmax(300, thrMax), "km/h", R.vmaxSL[0], R.vmaxSL[1]);
    float va = vmax(R.altForVmax, thrMax);
    char lab[64];
    std::snprintf(lab, sizeof(lab), "top speed at %.0f m (TAS)", R.altForVmax);
    check(lab, va, "km/h", R.vmaxAlt[0], R.vmaxAlt[1]);
    std::printf("    (Mach %.2f there)\n", va / 3.6f / isa(R.altForVmax).a);
    // ---- stall (power idle, decelerate holding altitude)
    // stall: decelerate at ~2 km/h per second (throttle controls the rate) while holding altitude;
    // the stall speed is the lowest IAS before the altitude can no longer be held
    auto stall = [&](bool landing) {
        float v0 = (landing ? std::min(R.stallLanding[1] * 1.35f, d.flapSpeed * 0.92f) : R.stallClean[1] * 1.35f);
        startAir(s, d, 1500, v0, landing);
        float minIas = 1e9f, thr = 0.3f;
        float aLimSave = s.aLim;
        s.aLim = d.fbw ? (d.fbwAlphaMax - 0.5f) * kDeg2Rad : 1.0f;   // the test pilot may pull to the stall
        for (int i = 0; i < 300 * 120; ++i) {
            float target = v0 - 2.0f * s.t;
            thr = std::clamp(thr + (target - s.fm.ias() * 3.6f) * dt * 0.05f, 0.0f, 1.0f);
            s.in.throttle = thr;
            s.holdAlt(1500, dt);
            s.holdBank(0);
            s.step(dt);
            minIas = std::min(minIas, s.fm.ias());
            if (verbose && i % 240 == 0)
                std::printf("      stall%s t %.0f alt %.0f ias %.0f alpha %.1f g %.2f pitch %.2f thr %.2f flaps %.2f\n", landing ? "L" : "C", s.t, s.fm.pos.y,
                            s.fm.ias() * 3.6f, s.fm.alpha / kDeg2Rad, s.fm.gLoad, s.in.pitch, s.in.throttle, s.fm.flaps);
            if (s.fm.pos.y < 1475 && s.t > 4) break;
            if (d.fbw && s.fm.alpha > (d.fbwAlphaMax - 1.0f) * kDeg2Rad) break;
        }
        s.aLim = aLimSave;
        return minIas * 3.6f;
    };
    float vsClean = stall(false), vsLanding = stall(true);
    check("stall speed clean, power off (IAS)", vsClean, "km/h", R.stallClean[0], R.stallClean[1]);
    check("stall speed gear+flaps (IAS)", vsLanding, "km/h", R.stallLanding[0], R.stallLanding[1]);
    // ---- sustained turn at full power: a series of fixed-bank, altitude-held turns; once the speed
    // has settled, the fastest turn that still holds altitude (within the AoA / G limits) wins
    {
        float bestRate = 0, bestIas = 0, bestG = 0, bestBank = 0;
        float aLimSave = s.aLim;
        s.aLim = d.fbw ? s.aLim : Pilot::stallAlpha(d) * 0.95f;
        float gLim = d.gLimit * 0.95f;
        // Flown like a real sustained-turn test: hold a fixed load factor and keep the nose on the
        // horizon with bank (more bank when climbing, less when sinking); throttle holds the speed.
        for (float vs : {R.turnSpeed * 0.85f, R.turnSpeed, R.turnSpeed * 1.2f})
        for (float gT = 1.5f; gT <= gLim; gT += 0.5f) {
            float bank = std::acos(1.0f / gT) / kDeg2Rad;
            startAir(s, d, 1000, vs);
            float thr = thrMax, bankCmd = 0, altI = 0;
            float vsSum = 0, rateSum = 0, thrSum = 0;
            int n = 0;
            float prevH = s.fm.heading();
            bool limited = false;
            for (int i = 0; i < 70 * 120; ++i) {
                float ramp = std::min(1.0f, s.t / 4.0f);
                float hErr = 1000 - s.fm.pos.y;
                altI = std::clamp(altI + hErr * dt * 0.002f, -6.0f, 6.0f);
                // vertical lift share needed: cos(bank) = 1/G; fly less bank to climb back, more to descend
                float trimBank = std::acos(std::clamp(1.0f / std::max(s.fm.gLoad, 1.05f), 0.0f, 1.0f)) / kDeg2Rad;
                bankCmd = ramp * std::clamp(0.5f * trimBank + 0.5f * bank - 0.08f * hErr + 0.4f * s.fm.vel.y - altI, 0.0f, 88.0f);
                s.holdBank(bankCmd);
                s.holdG(1.0f + (gT - 1.0f) * ramp, dt);
                s.holdHeading(s.fm.heading());   // no rudder input beyond the coordination assist
                s.in.yaw = 0;
                thr = std::clamp(thr + (vs - s.fm.ias() * 3.6f) * dt * 0.02f, 0.0f, thrMax);   // hold the test speed
                s.in.throttle = thr;
                s.step(dt);
                float hd = s.fm.heading(), dh = hd - prevH;
                if (dh > 180) dh -= 360;
                if (dh < -180) dh += 360;
                prevH = hd;
                if (s.t > 55) {
                    vsSum += s.fm.vel.y;
                    rateSum += dh;
                    ++n;
                    thrSum += thr;
                    float aMax = d.fbw ? d.fbwAlphaMax * kDeg2Rad : Pilot::stallAlpha(d) * 0.95f;
                    if (s.fm.alpha > aMax || s.fm.gLoad > d.gLimit) limited = true;
                }
            }
            bank = s.fm.bankDeg();
            float vsAvg = vsSum / std::max(1, n), rate = std::fabs(rateSum) / (n * dt);
            bool level = std::fabs(vsAvg) < 2.5f && std::fabs(s.fm.pos.y - 1000) < 120 && std::fabs(s.fm.ias() * 3.6f - vs) < 25;
            if (verbose)
                std::printf("      turn bank %.0f: %.1f deg/s at %.0f km/h, %.1f G, vs %.1f, alt %.0f %s\n", bank, rate, s.fm.ias() * 3.6f, s.fm.gLoad, vsAvg,
                            s.fm.pos.y, level && !limited ? "" : "(not sustained)");
            if (level && !limited && rate > bestRate) { bestRate = rate; bestIas = s.fm.ias() * 3.6f; bestG = s.fm.gLoad; bestBank = bank; }
        }
        s.aLim = aLimSave;
        check("sustained 360 turn at 1000 m", bestRate > 0 ? 360.0f / bestRate : 1e9f, "s", R.turnTime[0], R.turnTime[1]);
        std::printf("    (%.1f deg/s at %.0f km/h IAS, %.1f G, %.0f deg bank)\n", bestRate, bestIas, bestG, bestBank);
    }
    // ---- energy loss in a hard turn at military power
    {
        startAir(s, d, 1000, R.energyFrom);
        s.in.throttle = 1.0f;
        float v0 = s.fm.ias() * 3.6f;
        float bank = std::acos(1.0f / R.energyG) / kDeg2Rad;
        for (int i = 0; i < 10 * 120; ++i) {
            s.holdBank(bank);
            float gq = std::clamp(9000.0f / std::max(0.5f * isa(s.fm.pos.y).rho * s.fm.tas() * s.fm.tas(), 500.0f), 0.25f, 3.0f);
            if (d.fbw) s.in.pitch = (R.energyG - 1.0f) / (d.gLimit - 1.0f);
            else {
                s.iInt = std::clamp(s.iInt + (R.energyG - s.fm.gLoad) * dt * 0.2f * gq, -1.0f, 1.0f);
                s.in.pitch = std::clamp(s.iInt + 0.1f * (R.energyG - s.fm.gLoad) * gq - 0.3f * s.fm.pitchRate() * gq, -1.0f, 1.0f);
            }
            s.step(dt);
        }
        float loss = (v0 - s.fm.ias() * 3.6f) / 10.0f;
        char l2[64];
        std::snprintf(l2, sizeof(l2), "speed loss in a %.0f G turn", R.energyG);
        std::printf("    %-34s %9.1f km/h/s from %.0f km/h (altitude change %+.0f m)\n", l2, loss, v0, s.fm.pos.y - 1000);
        if (loss <= 0 && R.energyG >= 3) { std::printf("    energy: a hard turn should bleed speed\n"); ++fails; }
    }
    // ---- high-speed dive: Mach, and control stiffening (pitch rate from full aft stick)
    {
        startAir(s, d, 7000, R.cruiseIas);
        s.in.throttle = R.diveThrottle;
        float maxM = 0, maxIas = 0;
        for (int i = 0; i < 60 * 120 && s.fm.pos.y > 2500; ++i) {
            s.holdGamma(-40.0f, dt);
            s.holdBank(0);
            s.step(dt);
            maxM = std::max(maxM, s.fm.mach());
            maxIas = std::max(maxIas, s.fm.ias() * 3.6f);
        }
        check("dive (40 deg, 7000 -> 2500 m)", maxM, "Mach", R.diveMach[0], R.diveMach[1]);
        // pull-out authority at high speed vs normal speed
        auto pullRate = [&](float iasKmh) {
            startAir(s, d, 3000, iasKmh);
            float qmax = 0;
            for (int i = 0; i < 120; ++i) {
                s.in.pitch = 1.0f;
                s.step(dt);
                qmax = std::max(qmax, s.fm.pitchRate() / kDeg2Rad);
            }
            return std::make_pair(qmax, s.fm.gLoad);
        };
        auto lo = pullRate(R.cruiseIas * 0.8f), hi = pullRate(std::min(d.vne * 0.95f, maxIas));
        std::printf("    full aft stick for 1 s: %.0f deg/s at %.0f km/h, %.0f deg/s at %.0f km/h (%s)\n", lo.first, R.cruiseIas * 0.8f,
                    hi.first, std::min(d.vne * 0.95f, maxIas),
                    d.stiffenQ > 0 ? "stick forces limit the elevator at high speed" : "hydraulic / FBW: G limiter instead");
    }
    // ---- mouse aim (the instructor flies the nose to the aim point): a 90 degree turn, then a 20 degree climb
    for (int rl = 0; rl < 3; ++rl) {
        startAir(s, d, 1500, R.cruiseIas);
        s.in.throttle = 0.9f;
        Realism realism = (Realism)rl;
        float yaw0 = std::atan2(s.fm.forward().x, s.fm.forward().z);
        Vec3 aim(std::sin(yaw0 + kPi * 0.5f), 0, std::cos(yaw0 + kPi * 0.5f));   // 90 degrees to the left in world terms
        PilotInput pin = s.in;
        pin.mouseAim = true;
        pin.pitch = pin.roll = pin.yaw = 0;   // hands off: the instructor flies
        float t90 = -1, minAlt = 1e9f, maxAlt = -1e9f, maxG = 0, climbMax = -90;
        float h0 = s.fm.heading();
        for (int i = 0; i < 120 * 34 && s.fm.pos.y > 100; ++i) {
            float tt = i * dt;
            pin.aimDir = tt < 25 ? aim : normalize(aim + Vec3(0, std::tan(20 * kDeg2Rad), 0));
            Controls c = s.pilot.fly(s.fm, pin, realism, dt);
            s.fm.step(dt, c, flatGround);
            float dh = std::fabs(s.fm.heading() - h0);
            if (dh > 180) dh = 360 - dh;
            if (t90 < 0 && dh > 85) t90 = tt;
            if (tt < 25) { minAlt = std::min(minAlt, s.fm.pos.y); maxAlt = std::max(maxAlt, s.fm.pos.y); }
            if (tt > 25 && tt < 33) climbMax = std::max(climbMax, std::asin(std::clamp(s.fm.forward().y, -1.0f, 1.0f)) / kDeg2Rad);
            maxG = std::max(maxG, s.fm.gLoad);
            if (verbose && i % 60 == 0 && tt < 30)
                std::printf("      aim t %.1f hdg %.0f bank %+.0f pitch %+.1f alt %.0f vs %+.1f G %.2f alpha %.1f stick %+.2f %+.2f ias %.0f\n", tt, s.fm.heading(), s.fm.bankDeg(),
                            s.fm.pitchDeg(), s.fm.pos.y, s.fm.vel.y, s.fm.gLoad, s.fm.alpha / kDeg2Rad, c.pitch, c.roll, s.fm.ias() * 3.6f);
        }
        float climb = climbMax;
        static const char* rn[] = {"arcade", "realistic", "simulator"};
        std::printf("    mouse aim (%s): 90 deg turn in %.1f s (altitude %+.0f / %+.0f m, max %.1f G), nose up to %+.0f deg after a 20 deg climb command\n", rn[rl], t90,
                    minAlt - 1500, maxAlt - 1500, maxG, climb);
        if (t90 < 0 || t90 > 25 || minAlt < 1200 || std::fabs(climb - 20) > 8) { std::printf("    mouse aim: did not follow the aim point\n"); ++fails; }
    }
    // ---- landing: 3 deg approach at 1.3 Vs(landing config), flare, brakes
    {
        float vapp = vsLanding * 1.25f;
        startAir(s, d, 120, vapp, true);
        s.in.throttle = 0.35f;
        bool down = false;
        float sink = 0, touchIas = 0;
        Vec3 tp;
        float thrInt = 0.35f, tDown = 0;
        for (int i = 0; i < 240 * 120; ++i) {
            float h = s.fm.wheelHeight(flatGround);
            if (!down) {
                float target = h > 12 ? -3.0f : (h > 1.5f ? -1.2f : -0.4f);
                s.holdGamma(target, dt);
                thrInt = std::clamp(thrInt + (vapp - s.fm.ias() * 3.6f) * dt * 0.01f, 0.0f, 1.0f);
                s.in.throttle = h > 6 ? thrInt : 0.0f;
                s.holdBank(0);
                s.holdHeading(180);
                s.step(dt);
                if (verbose && i % 120 == 0)
                    std::printf("      land t %.0f h %.1f ias %.0f vs %.1f gamma pitch %.2f alpha %.1f thr %.2f\n", s.t, h, s.fm.ias() * 3.6f, s.fm.vel.y,
                                s.in.pitch, s.fm.alpha / kDeg2Rad, s.in.throttle);
                if (s.fm.onGround()) { down = true; sink = s.fm.lastImpact(); touchIas = s.fm.ias() * 3.6f; tp = s.fm.pos; tDown = s.t; }
            } else {
                s.in.throttle = 0;
                s.in.brake = s.t - tDown > 2.0f ? 1.0f : 0.0f;   // maximum braking two seconds after touchdown
                s.in.pitch = d.fbw ? 0.0f : (s.fm.ias() > 15 ? 0.0f : 0.3f);
                s.in.flaps = 1;
                s.in.airbrake = 1;   // speed brakes out on the rollout
                s.holdHeading(180);
                s.in.roll = std::clamp(-0.05f * s.fm.bankDeg(), -1.0f, 1.0f);
                s.step(dt);
                if (verbose && i % 240 == 0)
                    std::printf("      roll t %.0f ias %.0f thrust %.0f N onGround %d pitch %.1f\n", s.t, s.fm.ias() * 3.6f, s.fm.thrust, (int)s.fm.onGround(), s.fm.pitchDeg());
                if (s.fm.tas() < 1.0f) break;
            }
        }
        if (!down) { std::printf("    landing: never touched down\n"); ++fails; }
        else {
            float rollDist = std::hypot(s.fm.pos.x - tp.x, s.fm.pos.z - tp.z);
            std::printf("    touchdown at %.0f km/h IAS, sink %.2f m/s\n", touchIas, sink);
            check("landing roll with brakes", rollDist, "m", R.landingRoll[0], R.landingRoll[1]);
            int broken = 0;
            for (bool b : s.fm.gearBroken) broken += b;
            if (broken) {
                std::printf("    landing: %d gear legs broke:", broken);
                for (size_t g = 0; g < s.fm.gearBroken.size(); ++g)
                    if (s.fm.gearBroken[g]) std::printf(" %s", d.gear[g].name.c_str());
                std::printf("\n");
                ++fails;
            }
            if (sink > 3.0f) { std::printf("    landing: hard landing\n"); ++fails; }
        }
    }
    // ---- spin and recovery (piston fighter)
    if (R.spin) {
        startAir(s, d, 2500, 220);
        s.in.throttle = 0;
        float maxYaw = 0, recovered = -1;
        int phase = 0;
        float tPhase = 0;
        for (int i = 0; i < 90 * 120; ++i) {
            float r = length(s.fm.omega);   // total rotation rate (a steep spin rolls more than it yaws)
            if (phase == 0) {   // stall: full aft stick, then full left rudder
                s.in.pitch = 1;
                s.in.yaw = s.fm.alpha > Pilot::stallAlpha(d) * 0.9f ? -1.0f : 0.0f;
                s.in.roll = 0;
                if (r > 1.0f && s.fm.alpha > Pilot::stallAlpha(d)) { phase = 1; tPhase = s.t; }
            } else if (phase == 1) {   // let it spin for 4 s
                s.in.pitch = 1;
                s.in.yaw = -1;
                maxYaw = std::max(maxYaw, r);
                if (s.t - tPhase > 4) { phase = 2; tPhase = s.t; }
            } else {   // recovery (PARE): idle, ailerons neutral, full rudder against the turn needle, stick forward
                float turn = s.fm.rot.rotate(s.fm.omega).y;   // rotation about the vertical: + = turning left
                bool rotating = std::fabs(turn) > 0.25f || s.fm.alpha > Pilot::stallAlpha(d) * 0.8f;
                s.in.yaw = rotating ? (turn > 0 ? 1.0f : -1.0f) : 0.0f;
                s.in.pitch = rotating ? -0.5f : 0.0f;
                s.in.roll = 0;
                if (!rotating && s.t - tPhase > 0.5f && recovered < 0) recovered = s.t - tPhase;
                if (recovered > 0) break;
            }
            s.step(dt);
            if (verbose && i % 120 == 0)
                std::printf("      spin t %.0f phase %d alt %.0f ias %.0f alpha %.1f r %.0f p %.0f q %.0f\n", s.t, phase, s.fm.pos.y, s.fm.ias() * 3.6f,
                            s.fm.alpha / kDeg2Rad, s.fm.yawRate() / kDeg2Rad, s.fm.rollRate() / kDeg2Rad, s.fm.pitchRate() / kDeg2Rad);
        }
        std::printf("    spin: entered %s (max rotation %.0f deg/s), recovered %s\n", phase > 0 ? "yes" : "NO", maxYaw / kDeg2Rad,
                    recovered > 0 ? (std::to_string((int)(recovered * 10) / 10.0f).substr(0, 4) + " s after recovery input").c_str() : "NO");
        if (phase == 0 || recovered < 0) ++fails;
        std::printf("    altitude lost in the spin: %.0f m\n", 2500 - s.fm.pos.y);
    }
}

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : "data/aircraft";
    // reference ranges from public performance data (P-51D at ~4200 kg, F-16C at ~11 t, B-52H at ~140 t)
    // Reference windows. P-51D: flight manual / test data at ~4200 kg (stall 100-105 mph IAS clean,
    // climb ~3400 ft/min, 437 mph TAS at 25,000 ft, sustained turn ~22-25 s). F-16C at ~12 t,
    // military power for the climb (afterburner roughly doubles it), M1.2 at sea level, M2.0 at
    // altitude. B-52H at ~132 t (light: T/W 0.47, so takeoff and climb are far shorter than the
    // 220 t book figures; at sea level it can exceed its 650 km/h IAS limit), Mmo 0.90.
    std::vector<Ref> refs = {
        {"p51d.acf", {300, 650}, {150, 215}, {14, 22}, {560, 650}, {660, 720}, 7600, {150, 190}, {130, 175}, {19, 28}, 300, 4, 500,
         {0.72, 0.84}, {200, 900}, 280, 420, 1.0f, 0.3f, true, 1.0f},
        {"f16c.acf", {250, 900}, {260, 360}, {80, 200}, {1250, 1520}, {1950, 2250}, 11000, {170, 280}, {160, 270}, {14, 23}, 650, 7, 800,
         {0.95, 1.6}, {450, 1300}, 600, 750, 1.1f, 0.0f, false, 1.0f},
        {"b52h.acf", {550, 1600}, {230, 320}, {15, 40}, {880, 1100}, {880, 1030}, 9000, {190, 270}, {160, 245}, {35, 120}, 450, 1.8f, 500,
         {0.80, 0.97}, {700, 2200}, 450, 500, 1.0f, 1.0f, false, 0.0f},
    };
    const char* only = std::getenv("FT_ONLY");   // e.g. FT_ONLY=f16c to run one aircraft
    for (const Ref& r : refs)
        if (!only || std::string(r.file).find(only) != std::string::npos) testAircraft(dir, r);
    std::printf(fails ? "\nFAILED (%d)\n" : "\nPASSED\n", fails);
    return fails ? 1 : 0;
}
