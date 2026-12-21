// Phase 6 Fix Pass: Drivable vehicles (Humvee, BM-21 Grad, Yukon, Savana, Police Boat),
// articulated rolling/steering wheels with suspension, literal ArchGame_Ultra BM-21
// 40-tube launcher + visible rockets + boost/ballistic physics + PUBG-style trajectory
// preview + tactical map strike solver + ICBM Silo.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyID.h>
#include "assets/ModelPak.h"
#include "core/Math.h"
#include "game/FrameData.h"
#include "game/MeshBank.h"

namespace ag {

class Simulation;
class SandField;
class Particles;

enum class VehicleKind : int {
    Humvee = 0,
    BM21Grad = 1,
    Yukon = 2,
    Savana = 3,
    PoliceBoat = 4,
    Count = 5
};

enum class GradFireMode : int {
    Single = 0,      // 1 rocket per trigger
    ShortBurst = 1,  // 6 rockets ripple
    FullSalvo = 2,   // 40 rockets ripple (~20 s)
    Count = 3
};

struct WheelDef {
    Vec3 center;
    float radius = 0.50f;
    bool isFront = false;
};

struct TrajectoryPreview {
    bool valid = false;
    bool inRange = true;
    Vec3 impactPos;
    float rangeM = 0.0f;
    float flightTimeS = 0.0f;
    float dispersionM = 10.0f;
    std::vector<Vec3> points;
};

struct Vehicle {
    VehicleKind kind = VehicleKind::Humvee;
    Vec3 pos;
    Vec3 vel;
    float yaw = 0.0f;            // radians; forward = (-sin(yaw), 0, -cos(yaw))
    float pitch = 0.0f, roll = 0.0f;
    float speed = 0.0f;          // signed forward speed (m/s)
    Vec3 drift;                  // velocity taken from flood water (m/s)
    float steer = 0.0f;          // front wheel steer angle (rad, +left / -right)
    float wheelSpin = 0.0f;      // wheel rotation (rad, increases when moving forward)
    float wheelRadius = 0.50f;   // nominal road wheel radius (m)
    float suspPhase = 0.0f;      // suspension vertical oscillation phase
    float suspOffset = 0.0f;     // current suspension bounce (m)
    float hp = 100.0f, maxHp = 100.0f;
    bool wreck = false;
    bool voxelizedWreck = false;
    bool occupied = false;
    bool isTraffic = false;
    bool isHostileConvoy = false;
    Vec3 homePos;
    Vec3 lastTrackPos;
    bool hasLastTrack = false;

    // BM-21 Grad articulated launcher & 40-tube rocket pack (ported from ArchGame_Ultra.cpp)
    float turretYaw = 0.0f;      // pod azimuth (world radians)
    float turretPitch = 0.25f;   // pod elevation (radians, 0.02 .. 0.96)
    float targetYaw = 0.0f;
    float targetPitch = 0.25f;
    float recoilRock = 0.0f;     // chassis recoil kick (0..1)
    float jackDeploy = 0.0f;     // rear stabilizer jacks (0=stowed, 1=planted)
    bool hasMapLock = false;
    Vec3 mapLockPos;
    GradFireMode fireMode = GradFireMode::FullSalvo;
    int rocketsLeft = 40;
    int nextTube = 0;
    int burstRemaining = 0;
    bool salvoActive = false;
    float salvoTimer = 0.0f;
    float reloadTimer = 0.0f;
    float reloadTotal = 4.0f;
    uint8_t tubeState[40] = {};  // 0=empty, 1=loaded, 2=launching out of tube
    float tubeLaunchT[40] = {};
    float flashTimer = 0.0f;
    JPH::BodyID bodyId;
    Vec3 flashPos;
};

struct GradRocket {
    Vec3 p, v;
    float life = 0.0f;
    float spin = 0.0f;
    bool alive = true;
};

struct IcbmSilo {
    Vec3 padPos;
    Vec3 targetPos;
    bool hasTarget = false;
    int phase = 0;               // 0 ready, 1 countdown, 2 ballistic flight, 3 bunker-buster penetration
    float countdown = 0.0f;
    float penTimer = 0.0f;
    Vec3 penPos;
    float flightT = 0.0f;
    float totalFlightT = 26.0f;
    float apogeeM = 36000.0f;
    Vec3 pos;
    Vec3 dir{0, 1, 0};
    float altM = 0.0f;
    float speedKmh = 0.0f;
    std::string status = "READY ON PAD";
    float curSpeedMs = 0.0f;
    JPH::BodyID bodyId;
};

struct VehicleInput {
    float throttle = 0.0f;       // +1 forward, -1 brake/reverse
    float steer = 0.0f;          // -1 left, +1 right
    bool turbo = false;
    bool handbrake = false;
    bool fire = false;
    bool firePressed = false;    // rising edge LMB (toggles salvo start/stop)
    bool stopSalvo = false;      // Space key stops active BM-21 salvo
    bool reload = false;
    bool cycleFireMode = false;
    float aimYaw = 0.0f;         // world azimuth (radians, forward = -sin(y), -cos(y))
    float aimPitch = 0.30f;      // elevation (radians, 0.02..0.96)
    float manualYawDelta = 0.0f; // optional keyboard turret slew
    float manualPitchDelta = 0.0f;
};

class VehicleSystem {
public:
    static constexpr float kGradRailTime = 0.14f;      // 140 ms rocket acceleration in tube
    static constexpr float kGradRippleInterval = 0.50f;// 0.5 s ripple -> 40 rockets in ~20 s
    static constexpr float kGradBoostTime = 1.80f;     // 1.8 s solid-fuel motor burn
    static constexpr float kGradInitSpeed = 52.0f;     // tube exit speed (m/s)
    static constexpr float kGradBoostAccel = 62.0f;    // motor burn accel (m/s^2)
    static constexpr float kGradDrag = 0.00038f;       // quadratic air drag
    static constexpr float kGradDispersionRad = 0.011f;// ~1.1% angular dispersion
    static constexpr float kGradMinRange = 120.0f;
    static constexpr float kGradMaxRange = 4200.0f;

    using ExplodeFn = std::function<void(const Vec3& pos, float radius, float power)>;
    using ConvoyKillFn = std::function<void()>;
    using IcbmHitFn = std::function<void(const Vec3& pos)>;
    using LaunchSfxFn = std::function<void(const Vec3& pos)>;

    void shutdown(Simulation* sim);
    void init(MeshBank& bank, const ModelPak& pak, Simulation* sim, const Vec3& airbaseOrigin, bool spawnIcbm = false, const Vec3* icbmPosOverride = nullptr, bool skipDefaultVehicles = false);
    void spawnConvoy(const Vec3& nearPos, int count, Simulation* sim);
    void syncTrafficCap(int qualityPreset, bool ambientTrafficEnabled, Simulation* sim, const Vec3& focus);

    // Player enter/exit
    int findNearestEnterable(const Vec3& p, float maxDist) const;
    bool enter(int idx);
    bool exit(Vec3& outExitPos);
    int occupiedIndex() const { return activeIdx_; }
    Vehicle* activeVehicle() { return (activeIdx_ >= 0 && activeIdx_ < (int)vehicles_.size()) ? &vehicles_[activeIdx_] : nullptr; }
    const Vehicle* activeVehicle() const { return (activeIdx_ >= 0 && activeIdx_ < (int)vehicles_.size()) ? &vehicles_[activeIdx_] : nullptr; }
    Vehicle* findBm21();

    // Shared ballistic physics integrator (used by BOTH live rockets AND trajectory preview!)
    static void stepRocketBallistics(Vec3& p, Vec3& v, float life, float dt, const Vec3& wind);
    static TrajectoryPreview simulateTrajectory(const Vec3& muzzle, const Vec3& dir, const Vec3& wind, Simulation* sim);
    static bool solveBallisticAim(const Vec3& origin, const Vec3& target, const Vec3& wind, Simulation* sim,
                                  float& outYaw, float& outPitch, float& outFlightTime, float& outRange);

    // Command BM-21 strike on a tactical map coordinate
    bool setBm21MapTarget(const Vec3& target, const Vec3& wind, Simulation* sim, bool startSalvo);
    const TrajectoryPreview& lastPreview() const { return lastPreview_; }

    // ICBM controls
    bool hasIcbm() const { return icbmActive_; }
    IcbmSilo& icbm() { return icbm_; }
    const IcbmSilo& icbm() const { return icbm_; }
    void setIcbmTarget(const Vec3& tgt) { icbm_.targetPos = tgt; icbm_.hasTarget = true; }
    bool launchIcbm();

    void step(float dt, const VehicleInput& in, Simulation* sim, SandField* sand, Particles* particles,
              const Vec3& wind, float powerMult, float reloadSec,
              const ExplodeFn& onExplode, const ConvoyKillFn& onConvoyKill,
              const IcbmHitFn& onIcbmHit, const LaunchSfxFn& onLaunchSfx = nullptr);
    void damageNear(const Vec3& pos, float radius, float power, const ConvoyKillFn& onConvoyKill,
                    Simulation* sim = nullptr, const MeshBank* bank = nullptr, Particles* particles = nullptr);
    bool getIcbmRayHit(const Vec3& ro, const Vec3& rd, float maxT, float& outT, Vec3& outPoint, Vec3& outNormal) const;
    bool tryInterceptIcbm(const Vec3& hitPos, Simulation* sim, const MeshBank* bank, Particles* particles,
                          const ExplodeFn& onExplode);
    void emitFrame(FrameData& f, const ModelPak& pak, const Vec3& camPos, int qualityPreset, float night,
                   bool showWheelAxes = false) const;

    std::vector<Vehicle>& vehicles() { return vehicles_; }
    const std::vector<Vehicle>& vehicles() const { return vehicles_; }
    const std::vector<GradRocket>& gradRockets() const { return gradRockets_; }

    static const char* kindName(VehicleKind k);
    static const char* kindRole(VehicleKind k);
    static const char* fireModeName(GradFireMode m);
    static std::vector<WheelDef> defaultWheels(VehicleKind k);

private:
    void buildProceduralMeshes(MeshBank& bank);
    float sampleGround(Simulation* sim, float x, float z, float refY, bool& isWater) const;
    void fireOneGradTube(Vehicle& v, Particles* particles, const LaunchSfxFn& onLaunchSfx);
    void updateLaunchingTubes(Vehicle& v, float dt, Particles* particles);
    Vec3 gradTubeMuzzleWorld(const Vehicle& v, int tubeIdx, Vec3& outBreech, Vec3& outDir) const;

    std::vector<Vehicle> vehicles_;
    std::vector<GradRocket> gradRockets_;
    IcbmSilo icbm_;
    bool icbmActive_ = false;
    TrajectoryPreview lastPreview_;
    int activeIdx_ = -1;
    uint32_t rng_ = 0x51A7BEEFu;

    float frand() { rng_ = rng_ * 1664525u + 1013904223u; return ((rng_ >> 8) & 0xFFFF) / 65535.0f; }

    // Procedural fallback mesh ids (chassis without wheels + wheel + turntable + 40-tube rack + jack + rocket + icbm)
    int procBody_[(int)VehicleKind::Count] = {-1, -1, -1, -1, -1};
    int procBodyGlass_[(int)VehicleKind::Count] = {-1, -1, -1, -1, -1};
    bool hasVoxelSmesh_[(int)VehicleKind::Count] = {false, false, false, false, false};
    bool hasVoxelRocket_ = false;
    bool hasVoxelIcbm_ = false;
    int procWheel_ = -1;
    int procWheelCiv_ = -1;
    int procTurretBase_ = -1;
    int procLauncherPod_ = -1;
    int procJack_ = -1;
    int procRocket_ = -1;
    int procIcbm_ = -1;
    int procPad_ = -1;

    // Exact 40-tube geometry cached from veh_bm21 in ModelPak (literal ArchGame_Ultra.cpp)
    bool bm21HasExact_ = false;
    Vec3 bm21TurretPivot_{0.0f, 1.65f, 1.85f};
    Vec3 bm21PodPivot_{0.0f, 2.55f, 1.85f};
    float bm21RestPitch_ = 0.273734f;
    Vec3 bm21TubeFront_[40]{};
    Vec3 bm21TubeRear_[40]{};
    Vec3 bm21TubeDir_[40]{};
};

}  // namespace ag
