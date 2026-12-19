#include "flight/Pilot.h"

#include <algorithm>
#include <cmath>

namespace ag::flight {


float Pilot::stallAlpha(const AircraftDef& d) {
    // area-weighted main-wing stall angle (clean), including the finite-wing lift slope
    float sum = 0, w = 0;
    for (const Surface& s : d.surfaces) {
        if (s.tail || std::fabs(s.normal.y) < 0.7f || s.control == Ctl::Airbrake) continue;
        const Airfoil& a = d.airfoils[(size_t)std::clamp(s.airfoil, 0, (int)d.airfoils.size() - 1)];
        float k = a.cla / (kPi * s.ar);
        float aw = a.cla / (std::sqrt(1 + k * k) + k);
        sum += (a.clmax * 0.92f / aw + a.alpha0 - s.incidence) * s.area;
        w += s.area;
    }
    return w > 0 ? sum / w : 0.26f;
}

float Pilot::stallSpeed(const FlightModel& fm) {
    const AircraftDef& D = *fm.def();
    float area = 0, clS = 0;
    for (const Surface& s : D.surfaces) {
        if (s.tail || std::fabs(s.normal.y) < 0.7f || s.control == Ctl::Airbrake) continue;
        const Airfoil& a = D.airfoils[(size_t)std::clamp(s.airfoil, 0, (int)D.airfoils.size() - 1)];
        float cl = a.clmax * 0.9f + (s.control == Ctl::Flap ? s.flapDcl * fm.flaps : 0.0f);
        area += s.area;
        clS += cl * s.area;
    }
    if (area <= 0 || clS <= 0) return 50.0f;
    float rho = isa(fm.pos.y).rho;
    return std::sqrt(2.0f * fm.mass() * kG / (rho * clS));
}

namespace {
float wrapPi(float a) {
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}
}  // namespace

// The Arcade instructor (GTA V / War Thunder arcade): the player points the mouse where the
// aircraft should GO. An outer loop turns the flight path towards the aim at a rate that the
// envelope allows (G comfort limit, 82 % of the lift the wing has at this speed, AoA limit),
// works out the lift vector that does it (plus what holds the path against gravity), and
// inner loops roll onto that lift vector (bank-limited, critically damped) and fly the load
// factor, with the rudder keeping the ball centred. On the ground it steers down the runway
// and rotates at 1.12 Vs; near the ground it never flies the path into the terrain (gear up)
// and flares the descent (gear down).
Controls Pilot::flyArcade(const FlightModel& fm, const PilotInput& in, float dt, Controls c) {
    const AircraftDef& D = *fm.def();
    arc = ArcadeState();
    const float p = fm.rollRate(), q = fm.pitchRate(), r = fm.yawRate();
    const Atmosphere atm = isa(fm.pos.y);
    const float V = std::max(fm.tas(), 1.0f);
    const float qd = 0.5f * atm.rho * V * V;
    const float gq = std::clamp(9000.0f / std::max(qd, 500.0f), 0.25f, 3.0f);
    const bool onGround = fm.onGround();
    const float aStall = D.fbw ? D.fbwAlphaMax * kDeg2Rad : stallAlpha(D);
    const float aLim = aStall * (D.fbw ? 0.8f : 0.72f);
    const Vec3 fwd = fm.forward(), up = fm.up();
    const float vs = stallSpeed(fm);
    Vec3 aim = normalize(in.aimDir);

    // ---- ground: runway steering, tail / nose attitude, rotation at 1.12 Vs
    // speed trend along the path (filtered): is the aircraft still gaining energy?
    accel_ += ((V - lastV_) / std::max(dt, 1e-3f) - accel_) * std::min(1.0f, dt * 1.5f);
    lastV_ = V;
    // a touchdown latches: the airbrakes / spoilers come out and a gear-spring bounce stays a
    // bounce (the landing-roll law keeps flying, not the approach law) until a go-around
    if (onGround && c.throttle < 0.5f && in.gearDown && !landed_) {
        landed_ = true;
        landedTheta_ = fm.pitchDeg() * kDeg2Rad;
    }
    if (c.throttle > 0.7f || in.agl > 6.0f || !in.gearDown) landed_ = false;
    if (onGround || (landed_ && in.agl < 6.0f)) {
        rudInt_ = 0;
        float aimHdg = std::atan2(aim.x, -aim.z), hdg = std::atan2(fwd.x, -fwd.z);
        float yawErr = wrapPi(aimHdg - hdg);
        float yaw = std::clamp(2.2f * yawErr - 1.2f * r, -1.0f, 1.0f);
        bool tailDragger = false, noseWheel = false;
        for (const Gear& g : D.gear) {
            if (g.pos.z < -2.0f) tailDragger = true;
            if (g.pos.z > 1.0f) noseWheel = true;
        }
        tailDragger = tailDragger && !noseWheel;
        float theta = fm.pitchDeg() * kDeg2Rad;
        float vRot = 1.12f * vs;
        float pitch;
        if (c.throttle < 0.5f && V > 8.0f) {
            c.airbrake = 1.0f;   // lift dump
            // landing roll: keep it on the ground. A tail-dragger holds the stick back and its
            // brakes ease off as the tail comes up (no nose-over); a nose-wheel aircraft keeps
            // its nose down (no lift, no bounce). The elevator starts from the approach trim.
            if (tailDragger) {
                // fast: hold the attitude (a yank would fly it off again); slow: stick back, tail down
                pitch = V > 0.75f * vs ? std::clamp(-0.05f - 0.8f * q * gq, -0.4f, 0.25f) : 0.6f;
                c.brake *= std::clamp((theta / kDeg2Rad - 2.0f) / 5.0f, 0.0f, 1.0f);
            } else {
                // hold the touchdown attitude less 2 deg (the wing must not fly it off again)
                float gl = std::min(gq, 1.8f);
                float e = landedTheta_ - 2.0f * kDeg2Rad - theta;
                elevInt_ = std::clamp(elevInt_ + e * dt * 1.5f * gl, -1.0f, 0.2f);
                pitch = std::clamp(elevInt_ + (2.0f * e - 0.8f * q) * gl, -1.0f, 0.2f);
            }
        } else if (V >= vRot && c.throttle > 0.7f) {   // takeoff power: rotate
            arc.rotating = true;
            float thetaRot = std::clamp(aLim * 0.62f, 6.0f * kDeg2Rad, 10.0f * kDeg2Rad);
            // the integrator overcomes the main gear's nose-down moment (heavy jets, tricycle gear)
            elevInt_ = std::clamp(elevInt_ + (thetaRot - theta) * dt * 3.0f * gq, -0.3f, 1.0f);
            pitch = std::clamp(elevInt_ + (2.5f * (thetaRot - theta) - 0.9f * q) * gq, -0.6f, 1.0f);
        } else if (tailDragger) {
            // three-point roll: the tail wheel stays down and keeps steering until rotation
            pitch = 0.35f;
            elevInt_ = 0.35f;
        } else {
            pitch = std::clamp((1.5f * (0.0f - theta) - 0.6f * q) * gq, -0.3f, 0.3f);
            elevInt_ = 0;
        }
        float roll = std::clamp((-1.5f * fm.bankDeg() * kDeg2Rad - 0.5f * p) * gq, -1.0f, 1.0f);
        c.pitch = std::fabs(in.pitch) > 0.05f ? in.pitch : pitch;
        c.roll = std::fabs(in.roll) > 0.05f ? in.roll : roll;
        c.yaw = std::fabs(in.yaw) > 0.05f ? in.yaw : yaw;
        if (D.fbw) {   // FBW on the ground: the stick is direct (see fly())
            c.roll = std::clamp(c.roll, -1.0f, 1.0f);
        }
        return c;
    }

    // ---- terrain floor (gear up) and auto-flare (gear down) act on the aim's climb angle
    {
        float aimPitch = std::asin(std::clamp(aim.y, -1.0f, 1.0f));
        float hz = std::sqrt(aim.x * aim.x + aim.z * aim.z);
        float limit = -kPi;
        if (false && !in.gearDown && in.agl < 40.0f) {
            limit = 0.0f;
            arc.floorActive = false;
        } else if (in.gearDown && in.agl < 25.0f && c.throttle > 0.7f) {
            // climb-out after lift-off (or a go-around): up to 7 deg once the tail is clear
            limit = std::min(7.0f, 1.5f + std::max(in.agl, 0.0f) * 1.1f) * kDeg2Rad;
            arc.floorActive = aimPitch < limit;
        } else if (in.gearDown && in.agl + std::min(fm.vel.y, 0.0f) * 1.5f < 30.0f) {
            // a landing: a normal approach (no steeper than 5 deg) down to the flare, then the descent
            // shallows to -0.5 deg at the wheels over the last ~8 m - a flare and a short float, not a
            // kilometre of it (it starts early enough for the sink rate: the height 1.5 s from now)
            // (the flare height grows with the mass: a heavy bomber rotates slowly and starts higher)
            float hPred = std::max(in.agl + std::min(fm.vel.y, 0.0f) * 1.5f, 0.0f);
            float hFlare = std::clamp(8.0f * std::sqrt(D.massEmpty / 4500.0f), 8.0f, 30.0f);   // P-51 8 m, F-16 ~11 m, B-52 30 m
            limit = -std::clamp(hPred / hFlare * 5.0f, 0.5f, 5.0f) * kDeg2Rad;
            arc.flaring = aimPitch < limit;
        }
        if (aimPitch < limit && hz > 1e-3f) aim = normalize(Vec3(aim.x / hz * std::cos(limit), std::sin(limit), aim.z / hz * std::cos(limit)));
        // energy protection: the climb the instructor will fly shrinks as the speed falls towards
        // the stall (no zoom into a tail slide); below ~1.25 Vs it noses down to fly out of it
        float e = std::clamp((V / vs - 1.15f) / 1.25f, 0.0f, 1.0f);
        float ceiling = (-6.0f + 96.0f * e * e) * kDeg2Rad;
        // below 1.15 Vs: nose down progressively (to -35 deg) so the wing unloads and the speed returns
        if (V < 1.15f * vs) ceiling = -std::min(35.0f, 6.0f + 75.0f * (1.15f - V / vs)) * kDeg2Rad;
        // with power on and the speed holding, a normal climb is sustainable at any speed
        if (c.throttle > 0.7f && accel_ > -0.4f && V > 1.08f * vs) ceiling = std::max(ceiling, 12.0f * kDeg2Rad);
        // the flare wins over the energy ceiling (the lift envelope below still prevents a stall)
        if (arc.flaring || (in.gearDown && in.agl < 30.0f)) ceiling = std::max(ceiling, limit);
        aimPitch = std::asin(std::clamp(aim.y, -1.0f, 1.0f));
        hz = std::sqrt(aim.x * aim.x + aim.z * aim.z);
        if (aimPitch > ceiling) {
            Vec3 h = hz > 1e-3f ? Vec3(aim.x / hz, 0, aim.z / hz) : normalize(Vec3(fwd.x, 0, fwd.z) + Vec3(1e-4f, 0, 0));
            aim = normalize(h * std::cos(ceiling) + Vec3(0, std::sin(ceiling), 0));
            arc.alphaLimited = true;
        }
    }

    // ---- a roll key was let go: level the wings on the heading the aircraft has now (it does
    // not chase the heading it had when the key came up), then hand the aim back
    bool rollKey = std::fabs(in.roll) > 0.05f;
    if (rollOverride_ && !rollKey) { levelling_ = false; levelTime_ = 0; }
    rollOverride_ = rollKey;
    if (rollKey) levelling_ = false;
    if (levelling_) {
        levelTime_ += dt;
        if ((std::fabs(fm.bankDeg()) < 4.0f && std::fabs(p) < 0.1f) || levelTime_ > 6.0f) {
            levelling_ = false;
            arc.syncAim = true;
        }
    }
    arc.levelling = levelling_;
    // ---- outer loop: turn the flight path towards the aim
    Vec3 vdir = V > 12.0f ? fm.vel / V : fwd;
    if (levelling_) {   // fly the current path, wings level: the aim is the path itself
        Vec3 h(vdir.x, 0, vdir.z);
        aim = length(h) > 1e-3f ? normalize(h) * std::cos(std::asin(std::clamp(vdir.y, -0.5f, 0.5f))) + Vec3(0, std::clamp(vdir.y, -0.5f, 0.5f), 0)
                                : aim;
        aim = normalize(aim);
    }
    float cosA = std::clamp(dot(vdir, aim), -1.0f, 1.0f);
    float ang = std::acos(cosA);
    arc.pathErr = ang / kDeg2Rad;
    Vec3 perp = aim - vdir * cosA;
    float pl = length(perp);
    Vec3 u = pl > 1e-4f ? perp / pl : up;
    // the envelope: G comfort, the lift the wing has at this speed, the angle of attack
    float nComfort = std::min(D.gLimit * 0.75f, 6.0f);
    float nLift = 0.82f * (V / vs) * (V / vs);
    float nAlpha = fm.alpha > 0.03f ? std::max(1.0f, fm.gLoad * aLim / fm.alpha) : nComfort;
    float nAv = std::max(0.35f, std::min({nComfort, nLift, nAlpha}));
    arc.alphaLimited = nAv < nComfort - 0.01f;
    float wMax = kG * std::sqrt(std::max(nAv * nAv - 1.0f, 0.04f)) / V;
    // the fly-by-wire jet answers through its own G and roll-rate loops (more lag): a softer gain
    float wCmd = std::min((D.fbw ? 1.35f : 1.55f) * ang, wMax);
    Vec3 gUp(0, kG, 0);
    Vec3 gp = gUp - vdir * dot(gUp, vdir);   // lift that keeps the path straight
    Vec3 A = u * (V * wCmd) + gp;

    // ---- bank: roll the lift vector onto A (about the flight path)
    Vec3 lvlUp = gUp - vdir * dot(gUp, vdir);
    bool steep = length(lvlUp) < 0.3f * kG;   // near vertical: no horizon to bank against
    lvlUp = steep ? normalize(up - vdir * dot(up, vdir)) : normalize(lvlUp);
    Vec3 rightV = normalize(cross(vdir, lvlUp));
    Vec3 upP = up - vdir * dot(up, vdir);
    upP = length(upP) > 1e-3f ? normalize(upP) : lvlUp;
    float phi = std::atan2(dot(upP, rightV), dot(upP, lvlUp));
    float aV = dot(A, lvlUp), aR = dot(A, rightV);
    bool push = aV < 0 && ang < 0.6f && !steep;
    float phiDes = push ? -std::atan2(aR, -aV) : std::atan2(aR, aV);
    // no steeper bank than the wing can hold the height in (a heavy bomber, a slow aircraft)
    float bankLift = std::max(std::acos(1.0f / std::max(nAv, 1.05f)) - 3.0f * kDeg2Rad, 15.0f * kDeg2Rad);
    float bankMax = steep ? kPi : (push ? 30.0f * kDeg2Rad : std::min(78.0f * kDeg2Rad, bankLift));
    phiDes = std::clamp(phiDes, -bankMax, bankMax);
    if (steep) phiDes = phi + std::clamp(wrapPi(phiDes - phi), -1.2f, 1.2f);
    // close to the aim the wings come level (no rocking on small corrections)
    if (!steep && ang < 0.05f && !push) phiDes *= ang / 0.05f;
    arc.bankCmd = phiDes / kDeg2Rad;
    // A / D in arcade: a bank command (hold: roll smoothly into a 70 deg level turn; let go: level)
    const bool holdPath = rollKey || levelling_;
    if (holdPath && !steep) {
        phiDes = rollKey ? std::clamp(in.roll, -1.0f, 1.0f) * 70.0f * kDeg2Rad : 0.0f;
        arc.bankCmd = phiDes / kDeg2Rad;
    }
    float phiErr = wrapPi(phiDes - phi);
    float pMax = D.fbw ? 2.4f : 1.85f;
    float pDes = std::clamp(3.2f * phiErr, -pMax, pMax);

    // ---- load factor: the lift A asks for, along the wings' current up
    float nCmd = dot(A, upP) / kG;
    if (holdPath && !steep) nCmd = dot(gp, lvlUp) / (kG * std::max(std::cos(phi), 0.35f));   // a level, coordinated turn
    // rolling in or out of a turn: never more vertical lift than the path needs (otherwise a
    // fast-rolling jet zooms up while the wings pass through the shallower bank angles). The vertical need has its own flight-path-angle loop: with
    // the aim far behind, the turn vector is all lateral and carries no height correction.
    if (!steep && !push && std::cos(phi) > 0.15f) {
        float gamma = std::asin(std::clamp(vdir.y, -1.0f, 1.0f)), gammaAim = std::asin(std::clamp(aim.y, -1.0f, 1.0f));
        float aNeed = dot(gp, lvlUp) + V * std::clamp(0.5f * (gammaAim - gamma), -0.06f, 0.06f) * 3.0f;
        nCmd = std::min(nCmd, std::max(aV, aNeed) / (kG * std::cos(phi)));
    }
    nCmd = push ? std::max(nCmd, -0.6f) : std::max(nCmd, 0.2f);
    nCmd = std::min(nCmd, nAv);
    // slow and not yet diving: unload the wing (low G = low induced drag) so the speed comes back
    {
        float pathPitch = std::asin(std::clamp(vdir.y, -1.0f, 1.0f));
        if (V < 1.25f * vs && pathPitch > -25.0f * kDeg2Rad && !steep && in.agl > 40.0f)
            nCmd = std::min(nCmd, 0.35f + 0.65f * std::clamp((V / vs - 0.9f) / 0.35f, 0.0f, 1.0f));
    }
    // just off the runway: no more pitch than the rotation (tail strike if it settles)
    if (in.agl < 3.0f && fm.pitchDeg() > 12.0f) nCmd = std::min(nCmd, fm.gLoad - 0.25f);
    arc.nCmd = nCmd;

    float pitch, roll;
    if (D.fbw) {
        pitch = nCmd >= 1 ? (nCmd - 1) / (D.gLimit - 1) : (nCmd - 1) / (1 - D.gLimitNeg);
        roll = pDes / (D.fbwRollRate * kDeg2Rad);
    } else {
        float err = nCmd - fm.gLoad;
        // at low dynamic pressure (approach) the loop gains stop growing: a heavy airframe's
        // short period would otherwise ring
        float gl = std::min(gq, 1.8f);
        elevInt_ = std::clamp(elevInt_ + err * dt * 0.45f * gl, -1.0f, 1.0f);
        pitch = std::clamp(elevInt_ + 0.15f * err * gl - 0.75f * q * gl, -1.0f, 1.0f);
        // hard AoA guard (gusts, rolling pull-ups)
        if (fm.alpha > aLim && pitch > 0) { pitch *= std::clamp(1.0f - (fm.alpha - aLim) / (aStall - aLim), 0.0f, 1.0f); elevInt_ = std::min(elevInt_, pitch); }
        roll = std::clamp((0.42f * pDes + 0.6f * (pDes - p)) * gq, -1.0f, 1.0f);
    }
    // ---- rudder: ball in the middle (sideslip loop with a trim integrator for engine torque)
    rudInt_ = std::clamp(rudInt_ - fm.beta * dt * 1.2f * gq, -0.6f, 0.6f);
    float yaw = std::clamp(-2.6f * fm.beta * gq + rudInt_ - 0.15f * (r - p * std::sin(fm.alpha)) * gq, -1.0f, 1.0f);
    // keys override their own axis
    // pitch and rudder keys override their axis; the roll keys are the bank command above
    c.pitch = std::fabs(in.pitch) > 0.05f ? in.pitch : pitch;
    c.roll = roll;
    c.yaw = std::fabs(in.yaw) > 0.05f ? in.yaw : yaw;
    if (std::fabs(in.pitch) > 0.05f) elevInt_ = D.fbw ? 0.0f : std::clamp(in.pitch, -1.0f, 1.0f);
    return c;
}

Controls Pilot::fly(const FlightModel& fm, const PilotInput& in, Realism realism, float dt) {
    const AircraftDef& D = *fm.def();
    Controls c;
    c.throttle = in.throttle;
    c.flaps = in.flaps;
    c.gearDown = in.gearDown;
    c.airbrake = in.airbrake;
    c.brake = in.brake;
    c.trim = in.trim;
    c.engineOn = in.engineOn;
    c.assist = realism == Realism::Arcade ? 1.0f : 0.0f;
    Quat rinv = fm.rot.conj();
    // body rates with "pilot" signs: p = roll right, q = nose up, r = nose right
    float p = fm.rollRate(), q = fm.pitchRate(), r = fm.yawRate();
    Atmosphere atm = isa(fm.pos.y);
    float V = std::max(fm.tas(), 1.0f);
    float qd = 0.5f * atm.rho * V * V;
    // keep the loop gains roughly constant over the speed range
    float gq = std::clamp(9000.0f / std::max(qd, 500.0f), 0.25f, 3.0f);
    float aStall = stallAlpha(D) + fm.flaps * 2.0f * kDeg2Rad * 0.0f;
    float pitch = in.pitch, roll = in.roll, yaw = in.yaw;
    bool onGround = fm.onGround();
    const bool arcadeAim = in.mouseAim && realism == Realism::Arcade;
    if (arcadeAim) {
        Controls a = flyArcade(fm, in, dt, c);
        if (!D.fbw) return a;
        pitch = a.pitch;
        roll = a.roll;
        yaw = a.yaw;
    } else if (in.mouseAim) {
        // The instructor (mouse aim) works out the lift it needs: a turn of the nose towards the aim
        // direction plus what holds the flight path against gravity. It rolls the lift vector onto
        // that direction and flies the load factor, inside the G limits and below the stall.
        Vec3 aim = normalize(in.aimDir);
        Vec3 tb = rinv.rotate(aim);
        float lat = std::sqrt(tb.x * tb.x + tb.y * tb.y);
        Vec3 fwd = fm.forward();
        float cosA = std::clamp(dot(aim, fwd), -1.0f, 1.0f);
        float ang = std::acos(cosA);
        Vec3 perp = aim - fwd * cosA;
        float pl = length(perp);
        Vec3 u = pl > 1e-4f ? perp / pl : fm.up();
        Vec3 gUp(0, kG, 0);
        Vec3 gp = gUp - fwd * dot(gUp, fwd);                 // gravity compensation, perpendicular to the nose
        float wCmd = std::clamp(1.3f * ang, 0.0f, 1.2f);      // desired turn rate of the nose (rad/s)
        float A = V * wCmd;
        float gMax = D.gLimit * 0.9f * kG;
        float ug = dot(u, gp), disc = ug * ug - dot(gp, gp) + gMax * gMax;
        if (disc > 0) A = std::min(A, std::max(0.0f, -ug + std::sqrt(disc)));
        Vec3 aDes = u * A + gp;
        float aMag = length(aDes);
        Vec3 Lb = rinv.rotate(aMag > 1e-3f ? aDes / aMag : fm.up());
        // small corrections downwards are pushed, not flown by rolling inverted
        bool push = Lb.y < 0 && ang < 0.45f;
        if (push) Lb = Lb * -1.0f;
        // body x is the LEFT wing: lift wanted to the right has Lb.x < 0
        float rollErr = std::atan2(-Lb.x, Lb.y);
        // War Thunder-style instructor: smooth roll-in for turns, strong wings-level near aim point
        float wRoll = onGround ? 0.0f : std::clamp((ang - 0.07f) / 0.19f, 0.0f, 1.0f);
        float bank = fm.bankDeg() * kDeg2Rad;
        float rollCmd = wRoll * rollErr + (1.0f - wRoll) * std::clamp(-bank, -1.0f, 1.0f) * 0.95f;
        float aiRoll = std::clamp((2.1f * rollCmd - 0.55f * p) * gq, -1.0f, 1.0f);
        if (wRoll < 1.0f) rollErr *= wRoll;
        float c = std::max(0.0f, std::cos(rollErr));
        float nz = (push ? -1.0f : 1.0f) * (aMag / kG) * c + fm.up().y * (1.0f - c);
        if (Lb.y < 0 && c <= 0) nz = fm.up().y;               // still rolling over: just hold the path
        float aLim = (D.fbw ? D.fbwAlphaMax * kDeg2Rad : aStall) * 0.85f;
        // load factor scales with the angle of attack: the G available at the AoA limit
        if (fm.alpha > 0.03f) nz = std::min(nz, std::max(0.5f, fm.gLoad * aLim / fm.alpha));
        if (fm.alpha < -0.03f) nz = std::max(nz, std::min(-0.5f, fm.gLoad * (-aLim * 0.6f) / fm.alpha));
        nz = std::clamp(nz, D.gLimitNeg * 0.8f, D.gLimit * 0.9f);
        float pitchErr = std::atan2(tb.y, std::max(tb.z, 0.05f));
        float aiPitch;
        if (onGround) {
            aiPitch = std::clamp(2.4f * pitchErr - 0.45f * q, -0.3f, 0.75f);
            aiInt_ = std::clamp(aiPitch * 0.35f, 0.0f, 0.25f);
        } else if (D.fbw) {
            aiPitch = nz >= 1 ? (nz - 1) / (D.gLimit - 1) : (nz - 1) / (1 - D.gLimitNeg);
        } else {
            float err = nz - fm.gLoad;
            aiInt_ = std::clamp(aiInt_ + err * dt * 0.28f * gq, -1.0f, 1.0f);
            float finePitch = (1.0f - wRoll) * std::clamp(1.6f * pitchErr, -0.45f, 0.45f);
            aiPitch = std::clamp(aiInt_ + 0.14f * err * gq + finePitch - 0.45f * q * gq, -1.0f, 1.0f);
        }
        if (std::fabs(in.pitch) > 0.05f) aiInt_ = std::clamp(in.pitch, -1.0f, 1.0f);   // keys take over: hand back smoothly
        (void)lat;
        float yawErr = std::atan2(-tb.x, std::max(tb.z, 0.05f));
        // the instructor flies coordinated (ball in the middle) and fine-aims with the rudder
        float aiYaw = std::clamp(1.4f * yawErr * gq * (1.0f - wRoll) - 2.2f * fm.beta * gq, -1.0f, 1.0f);
        if (onGround) aiYaw = std::clamp(yawErr * 2.5f, -1.0f, 1.0f);   // smooth taxi steering
        // keys override the instructor on their axis
        pitch = std::fabs(in.pitch) > 0.05f ? in.pitch : aiPitch;
        roll = std::fabs(in.roll) > 0.05f ? in.roll : aiRoll;
        yaw = std::fabs(in.yaw) > 0.05f ? in.yaw : aiYaw;
    }
    // ---- assists
    bool protect = realism == Realism::Arcade || (realism == Realism::Realistic && in.mouseAim);
    if (realism != Realism::Simulator && !arcadeAim) {
        // auto-coordination: rudder against sideslip and yaw rate in turns
        // sideslip: beta > 0 = sliding towards the left wing (nose right of the flight path) -> left rudder
        float coord = std::clamp(-2.0f * fm.beta * gq, -0.6f, 0.6f);
        if (!onGround && std::fabs(in.yaw) < 0.05f) yaw = std::clamp(yaw + coord, -1.0f, 1.0f);
    }
    if (protect && !onGround && !D.fbw && !arcadeAim) {
        // stall / spin protection: stop pulling before the wing stalls, kill spin rates
        float aLim = aStall * (realism == Realism::Arcade ? 0.8f : 0.9f);
        if (fm.alpha > aLim * 0.8f && pitch > 0) pitch *= std::clamp(1.0f - (fm.alpha - aLim * 0.8f) / (aLim * 0.2f), -0.5f, 1.0f);
        if (fm.alpha < -aLim * 0.7f && pitch < 0) pitch *= 0.3f;
        if (std::fabs(r) > 0.8f) yaw = std::clamp(-r * 1.5f, -1.0f, 1.0f);
        float gLim = D.gLimit * 0.95f;
        if (fm.gLoad > gLim && pitch > 0) pitch *= std::clamp(1.0f - (fm.gLoad - gLim) * 0.5f, 0.0f, 1.0f);
    }
    // ---- fly-by-wire: the stick commands G and roll rate; AoA and G limiters are always on
    if (D.fbw) {
        float nzCmd = pitch >= 0 ? 1.0f + pitch * (D.gLimit - 1.0f) : 1.0f + pitch * (1.0f - D.gLimitNeg);
        if (onGround) nzCmd = 1.0f + pitch * 2.0f;
        float aMax = D.fbwAlphaMax * kDeg2Rad;
        float aExcess = fm.alpha - (aMax - 4.0f * kDeg2Rad);
        if (aExcess > 0) nzCmd = std::min(nzCmd, fm.gLoad - aExcess * 25.0f);
        nzCmd = std::clamp(nzCmd, D.gLimitNeg, D.gLimit);
        lastNzCmd = nzCmd;
        // C*-like law: G error plus strong pitch-rate damping; gains soften at low dynamic pressure
        float err = nzCmd - fm.gLoad;
        nzInt_ = std::clamp(nzInt_ + err * dt * 0.35f * gq, -1.0f, 1.0f);
        if (onGround) nzInt_ = 0;
        float damp = 0.35f + 0.25f * std::max(0.0f, gq - 1.0f) / gq;   // extra damping at low dynamic pressure
        pitch = onGround ? std::clamp(pitch, -1.0f, 1.0f)                // weight on wheels: direct link for rotation
                         : std::clamp((0.18f * err - damp * q) * gq + nzInt_, -1.0f, 1.0f);
        float pCmd = roll * D.fbwRollRate * kDeg2Rad;
        roll = std::clamp((pCmd - p) * 0.9f * gq * 0.25f, -1.0f, 1.0f);
        if (std::fabs(in.yaw) < 0.05f && !onGround && !arcadeAim) yaw = std::clamp(yaw - fm.beta * 3.0f * gq, -1.0f, 1.0f);
    }
    c.pitch = pitch;
    c.roll = roll;
    c.yaw = yaw;
    return c;
}

}  // namespace ag::flight
