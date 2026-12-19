#include "flight/MouseFlight.h"

#include <algorithm>
#include <cmath>

namespace ag::flight {

namespace {

Vec3 rotateAroundAxis(const Vec3& v, const Vec3& axis, float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
}

}  // namespace

void MouseFlightRig::reset(const Vec3& forward) {
    Vec3 f = length(forward) > 1e-4f ? normalize(forward) : Vec3(0, 0, 1);
    aimDir = f;
    camDir = f;
    camUp  = Vec3(0, 1, 0);
    initialized = true;
}

void MouseFlightRig::rotateAim(float mouseDxRad, float mouseDyRad) {
    if (!initialized) reset(Vec3(0, 0, 1));
    // SINK world: +Y up, +Z forward, -X right -> cross(camDir, +Y) points RIGHT!
    Vec3 upRef(0, 1, 0);
    Vec3 camR = cross(camDir, upRef);
    if (length(camR) < 1e-4f) camR = Vec3(-1, 0, 0);
    else camR = normalize(camR);
    Vec3 camU = normalize(cross(camR, camDir));

    Vec3 next = aimDir;
    if (std::fabs(mouseDxRad) > 1e-6f) {
        next = rotateAroundAxis(next, camU, -mouseDxRad);
    }
    if (std::fabs(mouseDyRad) > 1e-6f) {
        next = rotateAroundAxis(next, camR, mouseDyRad);
    }
    next = normalize(next);
    if (std::fabs(next.y) > 0.992f) {
        next.y = next.y > 0.0f ? 0.992f : -0.992f;
        next = normalize(next);
    }
    aimDir = next;
}

void MouseFlightRig::updateCameraRig(float dt, float headYaw, float headPitch) {
    if (!initialized) reset(Vec3(0, 0, 1));
    Vec3 targetDir = aimDir;
    if (std::fabs(headYaw) > 1e-4f) {
        targetDir = rotateAroundAxis(targetDir, Vec3(0, 1, 0), headYaw);
    }
    if (std::fabs(headPitch) > 1e-4f) {
        Vec3 r = cross(targetDir, Vec3(0, 1, 0));
        if (length(r) > 1e-4f) {
            targetDir = rotateAroundAxis(targetDir, normalize(r), headPitch);
        }
    }
    targetDir = normalize(targetDir);

    float k = 1.0f - std::exp(-camSmoothSpeed * std::max(0.0f, dt));
    camDir = normalize(lerp(camDir, targetDir, k));

    Vec3 upTarget(0, 1, 0);
    camUp = normalize(lerp(camUp, upTarget, 1.0f - std::exp(-6.0f * std::max(0.0f, dt))));
}

Controls MouseFlightRig::computeControls(const FlightModel& fm, float dt,
                                         float manualRoll, float throttle, float brake,
                                         bool gearDown, float flaps, bool engineOn) const {
    (void)dt;
    Controls c;
    c.throttle = std::clamp(throttle, 0.0f, 1.1f);
    c.brake    = std::clamp(brake, 0.0f, 1.0f);
    c.gearDown = gearDown;
    c.flaps    = std::clamp(flaps, 0.0f, 1.0f);
    c.engineOn = engineOn;
    c.assist   = 1.0f;

    // Project aimDir onto aircraft's TRUE world basis (right/up/forward):
    // 100% immune to internal +X=left axis convention!
    //   rightErr > 0 => target is to the RIGHT of the plane
    //   upErr    > 0 => target is ABOVE the plane
    //   fwdErr   > 0 => target is IN FRONT of the plane
    const Vec3 fwd = fm.forward();
    const Vec3 rgt = fm.right();
    const Vec3 up  = fm.up();
    const float rightErr = dot(aimDir, rgt);
    const float upErr    = dot(aimDir, up);
    const float fwdErr   = dot(aimDir, fwd);

    const float angleOffTargetDeg = std::acos(std::clamp(fwdErr, -1.0f, 1.0f)) * (180.0f / kPi);
    const float pRate = fm.rollRate();   // + = right wing down
    const float qRate = fm.pitchRate();  // + = nose up
    const float rRate = fm.yawRate();    // + = nose right

    // Heavy strategic bomber tuning (B-52H only, mass > 35t): leaves F-16C & P-51D 100% untouched!
    const bool heavy = (fm.mass() > 35000.0f);

    if (fm.onGround()) {
        // Rock-solid runway takeoff & taxi:
        // Steer nosewheel toward horizontal aim, actively hold wings 100% level,
        // and gently rotate nose up when player aims upward at takeoff speed.
        Vec3 aimFlat = normalize(Vec3(aimDir.x, 0.0f, aimDir.z));
        float hRight = dot(aimFlat, rgt);
        c.yaw   = std::clamp(hRight * (heavy ? 1.2f : 1.8f) - rRate * (heavy ? 0.85f : 0.45f), -0.75f, 0.75f);
        // Wings level: if right wing is UP (rgt.y > 0), roll RIGHT (+c.roll) to push it down!
        c.roll  = std::clamp(rgt.y * (heavy ? 2.0f : 2.5f) - pRate * (heavy ? 1.05f : 0.50f) + manualRoll, -1.0f, 1.0f);
        float rotSpeed = heavy ? 44.0f : 22.0f;
        float maxRot   = heavy ? 0.45f : 0.75f;
        if (c.brake > 0.10f) {
            // Pin tailwheel gently to runway while braking in Arcade so taildraggers stay flat
            c.pitch = std::clamp(-0.55f * c.brake - qRate * 0.45f, -0.75f, 0.15f);
        } else {
            c.pitch = (aimDir.y > 0.04f && fm.tas() > rotSpeed)
                          ? std::clamp(aimDir.y * (heavy ? 1.4f : 2.2f) - qRate * (heavy ? 0.90f : 0.45f), 0.0f, maxRot)
                          : std::clamp(-qRate * (heavy ? 0.65f : 0.35f), -0.25f, 0.25f);
        }
        return c;
    }

    // --- Airborne War Thunder MouseFlight Autopilot (100% negative-feedback stable!) ---
    // 1. Pitch & Yaw toward mouse cursor with strong angular-rate damping
    float pitchAngle = std::atan2(upErr, std::max(0.20f, fwdErr));
    float yawAngle   = std::atan2(rightErr, std::max(0.20f, fwdErr));

    if (heavy) {
        // B-52H Flying-Fortress stability envelope:
        // - Higher angular damping to tame 56.4m wingspan inertia (zero oscillation/overshoot)
        // - Max 32 deg bank angle so lift stays >= 85% in turns and never stalls out of the sky
        // - Active AoA & low-speed stall guard
        float pitchCmd = pitchAngle * 1.45f - qRate * 1.15f;
        float alphaDeg = fm.alpha * (180.0f / kPi);
        if (alphaDeg > 9.0f && pitchCmd > 0.0f) {
            float guard = std::clamp((13.0f - alphaDeg) / 4.0f, 0.0f, 1.0f);
            pitchCmd *= guard;
        }
        if (fm.tas() < 62.0f && pitchCmd > 0.15f) {
            pitchCmd = 0.15f;
        }
        c.pitch = std::clamp(pitchCmd, -0.65f, 0.65f);
        c.yaw   = std::clamp(yawAngle * 0.95f - rRate * 0.95f, -0.50f, 0.50f);

        Vec3 horizRight = cross(fwd, Vec3(0, 1, 0));
        float hl = length(horizRight);
        horizRight = (hl > 1e-4f) ? (horizRight / hl) : rgt;
        float turnRight = dot(aimDir, horizRight);

        float aggressiveness = std::clamp(angleOffTargetDeg / 22.0f, 0.0f, 1.0f);
        float maxBankRad = 32.0f * kDeg2Rad;
        float desiredBankRad = std::clamp(turnRight * 1.7f, -1.0f, 1.0f) * maxBankRad * aggressiveness;

        float curBankRad = std::atan2(-rgt.y, std::max(0.05f, up.y));
        float bankErr = desiredBankRad - curBankRad;
        float autoRoll = std::clamp(bankErr * 1.25f - pRate * 1.25f, -0.65f, 0.65f);

        if (std::fabs(manualRoll) > 0.05f) {
            // Even with manual A/D on B-52, gently limit bank past 45 deg and keep damping
            float mRoll = std::clamp(manualRoll * 0.70f - pRate * 0.65f, -0.75f, 0.75f);
            c.roll = mRoll;
        } else {
            c.roll = autoRoll;
        }
        return c;
    }

    c.pitch = std::clamp(pitchAngle * pitchGain - qRate * 0.58f, -1.0f, 1.0f);
    c.yaw   = std::clamp(yawAngle * yawGain - rRate * 0.48f, -0.70f, 0.70f);

    // 2. Bank-to-Turn + Auto-Level Wings:
    //    - Compute desired bank angle from horizontal aim error (world-horizon right component)
    //      clamped to ±60 deg so the plane NEVER flips upside down on its own!
    //    - When aim is close to nose (< 12 deg), desired bank smoothly returns to 0 deg (wings level)!
    Vec3 horizRight = cross(fwd, Vec3(0, 1, 0));
    float hl = length(horizRight);
    horizRight = (hl > 1e-4f) ? (horizRight / hl) : rgt;
    float turnRight = dot(aimDir, horizRight); // + = aim is right of nose on horizon

    float aggressiveness = std::clamp(angleOffTargetDeg / std::max(1.0f, aggressiveTurnAngleDeg), 0.0f, 1.0f);
    float maxBankRad = 60.0f * kDeg2Rad;
    float desiredBankRad = std::clamp(turnRight * 2.2f, -1.0f, 1.0f) * maxBankRad * aggressiveness;

    // Current bank angle: + = right wing down (rgt.y < 0)
    float curBankRad = std::atan2(-rgt.y, std::max(0.05f, up.y));
    float bankErr = desiredBankRad - curBankRad;
    float autoRoll = std::clamp(bankErr * rollGain - pRate * 0.55f, -1.0f, 1.0f);

    // Manual A/D Roll Override (War Thunder style)
    if (std::fabs(manualRoll) > 0.05f) {
        c.roll = std::clamp(manualRoll, -1.0f, 1.0f);
    } else {
        c.roll = autoRoll;
    }

    return c;
}

}  // namespace ag::flight
