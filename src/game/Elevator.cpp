#include "game/Elevator.h"

#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "core/FlatSet.h"
#include "core/Log.h"
#include "destruction/Destruction.h"
#include "game/Doors.h"
#include "game/FrameData.h"
#include "game/Script.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"

namespace ag {

namespace {
constexpr float kG = 9.81f;
constexpr int kRopes = 6;
constexpr int kChain = 24;
constexpr float kSub = 1.0f / 1200.0f;     // physics sub-step of the machine and ropes
constexpr float kCarHitch = 2.55f;         // rope hitch above the car floor (top of the car frame)
constexpr float kCwHeight = 2.8f;
constexpr float kMuAlpha = 0.20f * 3.14159265f;   // effective groove friction (undercut U-groove, ~0.2) x 180 deg wrap: traction limit T1/T2 = e^0.63 = 1.87
constexpr float kHitch = 1.0e5f;                  // hitch spring of each rope (N/m): equalises the rope tensions
constexpr float kRopeOnSheave = 20.0f;            // rope mass in the grooves (kg), moves with the sheave unless it slips
constexpr float kRopeDamp = 0.15f;                // damping of each span (fraction of critical): rope, hitch spring damper, guide shoes
// the generator's layout of the laboratory tower (tools/mapgen/destruction_lab.py): local coordinates of the box builder
constexpr int kMargin = 16, kBy = 16, kFH = 26, kTS = 2, kFloors = 20;
constexpr int kShaftX0 = 115, kShaftX1 = 143, kShaftZ0 = 83, kShaftZ1 = 109;   // lift shaft A (inside the core walls)
constexpr int kDoorX0 = 112, kDoorZ0 = 89, kDoorZ1 = 103, kDoorH = 19;          // its landing openings in the core's west wall
uint32_t rgbaf(float r, float g, float b) { return (uint32_t)(r * 255) | ((uint32_t)(g * 255) << 8) | ((uint32_t)(b * 255) << 16) | 0xFF000000u; }
Quat alignY(const Vec3& d) {   // rotation taking +Y onto d
    const Vec3 y(0, 1, 0);
    const float c = dot(y, d);
    if (c > 0.9999f) return Quat();
    if (c < -0.9999f) return Quat::axisAngle(Vec3(1, 0, 0), 3.14159265f);
    const Vec3 ax = normalize(cross(y, d));
    return Quat::axisAngle(ax, std::acos(std::clamp(c, -1.0f, 1.0f)));
}
void segment(FrameData& f, const Vec3& a, const Vec3& b, float r, uint32_t col, uint32_t flags = 0) {
    const Vec3 d = b - a;
    const float l = length(d);
    if (l < 1e-4f) return;
    f.cubes.push_back({(a + b) * 0.5f, alignY(d / l), Vec3(r, 0.5f * l, r), col, flags});
}
}  // namespace

void ElevatorSystem::claimLabTower(const world::Building& tower, DoorSystem& doors) {
    const int ax = tower.aabbMin[0] + kMargin, ay = tower.aabbMin[1], az = tower.aabbMin[2] + kMargin;
    doors.claim(ax + kDoorX0, ay, az + kDoorZ0 - 2, ax + kDoorX0 + 3, ay + kBy + kFloors * kFH + 40, az + kDoorZ1 + 2);
    doors.claim(ax + kDoorX0, ay, az + 117 - 2, ax + kDoorX0 + 3, ay + kBy + kFloors * kFH + 40, az + 131 + 2);   // shaft B: out of service
}

const world::Building* ElevatorSystem::findLabTower(const world::World& w) {
    const world::Building* best = nullptr;
    for (const world::Building& b : w.buildings)
        if (b.kind == world::BK_TOWER && (!best || b.aabbMax[1] - b.aabbMin[1] > best->aabbMax[1] - best->aabbMin[1])) best = &b;
    return best;
}

const char* ElevatorSystem::stateName(State s) {
    switch (s) {
        case State::Idle: return "Idle";
        case State::DoorOpening: return "Door Opening";
        case State::Boarding: return "Boarding";
        case State::DoorClosing: return "Door Closing";
        case State::Moving: return "Moving";
        case State::Approaching: return "Approaching Floor";
        case State::Leveling: return "Leveling";
        case State::Stopped: return "Stopped";
        case State::DoorOpeningAtDest: return "Door Opening at Destination";
        case State::Fault: return "Fault";
        case State::EmergencyStop: return "Emergency Stop";
    }
    return "?";
}

ElevatorSystem::ElevatorSystem(VoxelWorld& world, Physics& phys, Destruction& des, DoorSystem& doors, ScriptHost* scripts)
    : world_(world), phys_(phys), des_(des), doors_(doors), scripts_(scripts) {}

ElevatorSystem::~ElevatorSystem() {
    for (JPH::BodyID* b : {&carBody_, &cwBody_, &carDoorBody_})
        if (!b->IsInvalid()) { phys_.bi().RemoveBody(*b); phys_.bi().DestroyBody(*b); }
}

void ElevatorSystem::say(const std::string& s) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "[%7.2f] ", t_);
    log.push_back(buf + s);
    if (log.size() > 200) log.erase(log.begin());
    logf("elevator: %s", s.c_str());
}

float ElevatorSystem::carMass() const { return carEmpty_ + carLoad_ + (playerIn_ ? playerExtraKg : 0.0f); }
int ElevatorSystem::intactRopes() const {
    int n = 0;
    for (const ElevatorRope& r : ropes_) n += r.broken ? 0 : 1;
    return machineFell_ ? 0 : n;
}
Vec3 ElevatorSystem::carCentre() const { return Vec3(carX_, yCar_ + carHalf_.y, carZ_); }

bool ElevatorSystem::installLabTower(const world::Building& tower) {
    if (installed_) return true;
    const int ax = tower.aabbMin[0] + kMargin, ay = tower.aabbMin[1], az = tower.aabbMin[2] + kMargin;
    auto W = [&](int lx, int ly, int lz) { return world_.get(ax + lx, ay + ly, az + lz); };
    // check the layout against the voxels: the shaft is open on every storey, its walls stand, the landing openings carry a leaf
    int open = 0, walls = 0, leaves = 0;
    for (int f = 0; f < kFloors; ++f) {
        const int my = kBy + f * kFH + kTS + 10;
        for (int lx = kShaftX0 + 2; lx < kShaftX1 - 2; lx += 6)
            for (int lz = kShaftZ0 + 2; lz < kShaftZ1 - 2; lz += 6) open += W(lx, my, lz) == 0 ? 1 : 0;
        walls += (W(kDoorX0 + 1, my, kShaftZ0 + 1) != 0) + (W(kShaftX1 + 1, my, kShaftZ0 + 4) != 0);
        leaves += W(kDoorX0 + 1, kBy + f * kFH + kTS + 4, (kDoorZ0 + kDoorZ1) / 2) != 0 ? 1 : 0;
    }
    if (open < kFloors * 8 || walls < kFloors * 2 - 4 || leaves < kFloors - 2) {
        logf("elevator: lift shaft A of the tower does not match the expected layout (open %d, walls %d, leaves %d) - not installed", open, walls, leaves);
        return false;
    }
    const float vs = VS;
    shaftMin_ = Vec3((ax + kShaftX0) * vs, (ay + kBy) * vs, (az + kShaftZ0) * vs);
    shaftMax_ = Vec3((ax + kShaftX1) * vs, (ay + kBy + kFloors * kFH + kTS) * vs, (az + kShaftZ1) * vs);
    doorX_ = (ax + kDoorX0) * vs;
    doorZ0_ = (az + kDoorZ0) * vs;
    doorZ1_ = (az + kDoorZ1) * vs;
    machineFloorY_ = (ay + kBy + kFloors * kFH + kTS) * vs;
    landingY_.clear();
    for (int f = 0; f < kFloors; ++f) landingY_.push_back((ay + kBy + f * kFH + kTS) * vs);
    // the car stands at the landing side of the shaft, centred on the openings; the counterweight at the back
    carHalf_ = Vec3(0.72f, 1.25f, 0.82f);
    carX_ = shaftMin_.x + 0.06f + carHalf_.x;
    carZ_ = 0.5f * (doorZ0_ + doorZ1_);
    cwX_ = shaftMax_.x - 0.32f;
    cwZ_ = carZ_;
    sheaveR_ = 0.32f;
    sheaveX_ = carX_ + sheaveR_;
    sheaveZ_ = carZ_;
    sheaveY_ = machineFloorY_ + 0.95f;
    deflR_ = 0.30f;
    deflX_ = cwX_ - deflR_;

    // a pit under the lowest landing (1.5 m into the foundation) and rope holes through the machine-room floor
    uint64_t carved = 0;
    const int px0 = ax + kShaftX0, px1 = ax + kShaftX1, pz0 = az + kShaftZ0, pz1 = az + kShaftZ1;
    const int pyTop = ay + kBy + kTS, pyBot = pyTop - 12;
    for (int y = pyBot; y < pyTop; ++y)
        for (int z = pz0; z < pz1; ++z)
            for (int x = px0; x < px1; ++x)
                if (world_.get(x, y, z)) { world_.set(x, y, z, 0); ++carved; }
    pitY_ = pyBot * vs;
    const int my0 = ay + kBy + kFloors * kFH, my1 = my0 + kTS;
    for (float hx : {carX_ + 0.0f, cwX_})
        for (int y = my0; y < my1; ++y)
            for (int z = (int)std::floor((carZ_ - 0.35f) / vs); z <= (int)std::floor((carZ_ + 0.35f) / vs); ++z)
                for (int x = (int)std::floor((hx - 0.25f) / vs); x <= (int)std::floor((hx + 0.25f) / vs); ++x)
                    if (world_.get(x, y, z)) { world_.set(x, y, z, 0); ++carved; }
    des_.bookToFittings(carved);   // the pit and the rope holes: construction, booked so the voxel books stay closed
    carved_ = carved;

    // landing doors: the steel leaves in the openings become sliding doors the elevator drives
    claimLabTower(tower, doors_);
    landingDoors_.assign(kFloors, 0);
    for (int f = 0; f < kFloors; ++f) {
        std::vector<DoorVoxel> leaf;
        const int y0 = ay + kBy + f * kFH + kTS;
        for (int y = y0; y < y0 + kDoorH; ++y)
            for (int z = az + kDoorZ0; z < az + kDoorZ1; ++z)
                for (int x = ax + kDoorX0; x < ax + kDoorX0 + 3; ++x)
                    if (uint8_t v = world_.get(x, y, z)) leaf.push_back({x, y, z, v});
        if (!leaf.empty()) landingDoors_[(size_t)f] = doors_.addSliding(leaf, Vec3(0, 0, -1));
    }
    railOk_.assign(kFloors, 1);
    calls_.assign(kFloors, 0);

    // ropes, equilibrium at the ground floor
    ropes_.assign(kRopes, ElevatorRope());
    for (int i = 0; i < kRopes; ++i) {
        ropes_[(size_t)i].slack = 0.0015f * (float)((i * 7 + 3) % 5 - 2);   // +-3 mm: no two ropes are exactly the same length
        ropes_[(size_t)i].breakN = 62000.0f * (0.97f + 0.015f * (float)((i * 5) % 4));
    }
    yCar_ = landingY_[0];
    const float d1Top = sheaveY_ - (landingY_.back() + kCarHitch);
    const float deflY = machineFloorY_ + 0.35f;
    const float d2Bot = deflY - (pitY_ + 0.75f + kCwHeight);
    const float lTot = d1Top + d2Bot;
    const float d1 = sheaveY_ - (yCar_ + kCarHitch);
    const float d2 = lTot - d1;
    yCw_ = deflY - d2 - kCwHeight;
    u_ = 0; vRope_ = 0; theta_ = 0; omega_ = 0;
    retension(d1, d2);

    // bodies: the car (floor, roof, walls with a door opening), its door, the counterweight
    {
        JPH::StaticCompoundShapeSettings cs;
        const Vec3 h = carHalf_;
        const float t = 0.05f, open = 0.45f;   // wall thickness; half width of the door opening
        cs.AddShape(JPH::Vec3(0, -h.y - t, 0), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(h.x, t, h.z)));   // floor: its top flush with the landing sills
        cs.AddShape(JPH::Vec3(0, h.y - t, 0), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(h.x, t, h.z)));
        cs.AddShape(JPH::Vec3(h.x - t, 0, 0), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(t, h.y, h.z)));
        cs.AddShape(JPH::Vec3(0, 0, h.z - t), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(h.x, h.y, t)));
        cs.AddShape(JPH::Vec3(0, 0, -h.z + t), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(h.x, h.y, t)));
        const float side = 0.5f * (h.z - open);
        cs.AddShape(JPH::Vec3(-h.x + t, 0, h.z - side), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(t, h.y, side)));
        cs.AddShape(JPH::Vec3(-h.x + t, 0, -h.z + side), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(t, h.y, side)));
        cs.AddShape(JPH::Vec3(-h.x + t, h.y - 0.18f, 0), JPH::Quat::sIdentity(), new JPH::BoxShape(JPH::Vec3(t, 0.18f, open)));
        auto res = cs.Create();
        if (res.IsValid()) {
            JPH::BodyCreationSettings s(res.Get(), toJR(carCentre()), JPH::Quat::sIdentity(), JPH::EMotionType::Kinematic, Layers::MOVING);
            s.mUserData = makeUserData(BodyTag::Elevator, 1);
            carBody_ = phys_.bi().CreateAndAddBody(s, JPH::EActivation::Activate);
        }
        JPH::BodyCreationSettings sd(new JPH::BoxShape(JPH::Vec3(0.02f, h.y - 0.2f, open), 0.01f), // (thin: its convex radius must not exceed the half thickness)
                                     toJR(carCentre() + Vec3(-h.x - 0.03f, -0.15f, 0)),
                                     JPH::Quat::sIdentity(), JPH::EMotionType::Kinematic, Layers::MOVING);
        sd.mUserData = makeUserData(BodyTag::Elevator, 2);
        carDoorBody_ = phys_.bi().CreateAndAddBody(sd, JPH::EActivation::Activate);
        carDoorMax_ = 2.0f * open - 0.05f;
        JPH::BodyCreationSettings sw(new JPH::BoxShape(JPH::Vec3(0.16f, 0.5f * kCwHeight, 0.55f)), toJR(Vec3(cwX_, yCw_ + 0.5f * kCwHeight, cwZ_)),
                                     JPH::Quat::sIdentity(), JPH::EMotionType::Kinematic, Layers::MOVING);
        sw.mUserData = makeUserData(BodyTag::Elevator, 3);
        cwBody_ = phys_.bi().CreateAndAddBody(sw, JPH::EActivation::Activate);
    }
    installed_ = true;
    state_ = State::Idle;
    say("installed in lift shaft A: 20 landings, 6 ropes 10 mm (breaking load 62 kN each), car " + std::to_string((int)carEmpty_) +
        " kg, counterweight " + std::to_string((int)cwMass_) + " kg, traction sheave 640 mm, rated 2.0 m/s");
    return true;
}

int ElevatorSystem::currentFloor() const {
    int best = 0;
    float bd = 1e9f;
    for (int f = 0; f < floors(); ++f) {
        const float d = std::fabs(landingY_[(size_t)f] - yCar_);
        if (d < bd) { bd = d; best = f; }
    }
    return best;
}

bool ElevatorSystem::doorsClosed() const {
    if (carDoor_ > 0.01f) return false;
    for (uint32_t id : landingDoors_) {
        const Door* d = doors_.door(id);
        if (!id || !d) continue;
        if (d->broken || d->pos > 0.01f) return false;   // a landing door blown off leaves the shaft open
    }
    return true;
}

std::string ElevatorSystem::indicatorText() const {
    const int f = currentFloor();
    if (scripts_ && scripts_->ok()) {
        std::string s = scripts_->callStr("Button", "indicator", {{"floor", ScriptHost::Val::num(f)}, {"direction", ScriptHost::Val::num(dir_)}});
        if (!s.empty()) return s;
    }
    return (f == 0 ? std::string("G") : std::to_string(f)) + (dir_ > 0 ? "^" : dir_ < 0 ? "v" : "");
}

void ElevatorSystem::enterFault(const std::string& why, bool estop) {
    if (state_ == State::Fault || state_ == State::EmergencyStop) { if (fault_.empty()) fault_ = why; return; }
    state_ = estop ? State::EmergencyStop : State::Fault;
    fault_ = why;
    say(std::string(estop ? "EMERGENCY STOP: " : "FAULT: ") + why);
}

void ElevatorSystem::callAt(int floor) {
    if (floor < 0 || floor >= floors()) return;
    if (!calls_[(size_t)floor]) say("landing call at floor " + std::to_string(floor));
    calls_[(size_t)floor] = 1;
}
void ElevatorSystem::selectFloor(int floor) {
    if (floor < 0 || floor >= floors()) return;
    if (!calls_[(size_t)floor]) say("car call to floor " + std::to_string(floor));
    calls_[(size_t)floor] = 1;
}
void ElevatorSystem::emergencyStop() { enterFault("emergency stop pressed", true); }

void ElevatorSystem::breakRope(int i) {
    if (i < 0 || i >= (int)ropes_.size() || ropes_[(size_t)i].broken) return;
    ropes_[(size_t)i].broken = true;
    ropes_[(size_t)i].looseCar = true;
    say("rope " + std::to_string(i + 1) + " broken (test) - " + std::to_string(intactRopes()) + " left");
}
void ElevatorSystem::breakAll() {
    for (int i = 0; i < (int)ropes_.size(); ++i) breakRope(i);
}

void ElevatorSystem::reset() {
    for (ElevatorRope& r : ropes_) { r.broken = false; r.looseCar = r.looseCw = false; r.peak = 0; }
    brakeEnabled_ = safetyEnabled_ = true;   // (the developer switches go back in service too)
    rescue_ = doorsReleased_ = false;
    governorTripped_ = safetyEngaged_ = false;
    motorFailed_ = false;
    power_ = true;
    fault_.clear();
    state_ = State::Idle;
    peakDecel_ = impactSpeed_ = 0;
    test_.clear();
    // re-tension the ropes for where the car and counterweight are now (a technician re-roping the car)
    const float deflY = machineFloorY_ + 0.35f;
    retension(sheaveY_ - (yCar_ + kCarHitch), deflY - (yCw_ + kCwHeight));
    vCar_ = vCw_ = vRope_ = omega_ = 0.0f;
    slipping_ = false;
    machineFell_ = false;
    say("reset: ropes renewed, governor and safety gear reset, power on");
}

void ElevatorSystem::teleportCar(int floor) {
    if (floor < 0 || floor >= floors()) return;
    const float dy = landingY_[(size_t)floor] - yCar_;
    yCar_ += dy;
    yCw_ -= dy;
    vCar_ = vCw_ = 0;
    u_ += dy;   // the rope moved over the sheave with it
    omega_ = vRope_ = 0;
}

// ---------------------------------------------------------------------------------------------- physics
float ElevatorSystem::spanK(float l) const { return 1.0f / (std::max(0.3f, l) / ropeEA_ + 1.0f / kHitch); }

void ElevatorSystem::retension(float d1, float d2) {
    // unstretched lengths (at the current rope travel u) that hold the car and the counterweight still: each rope (with its
    // hitch spring) carries a sixth of the weight at its end
    const float chainW = kRopes * ropeKgPerM_ * kG;
    const float t1 = (carMass() * kG + chainW * std::max(0.0f, yCar_ - pitY_)) / kRopes;
    const float t2 = (cwMass_ * kG + chainW * std::max(0.0f, yCw_ - pitY_)) / kRopes;
    float l1 = d1, l2 = d2;
    for (int it = 0; it < 4; ++it) { l1 = d1 - t1 / spanK(l1); l2 = d2 - t2 / spanK(l2); }
    l1_0_ = l1 + u_;
    l2_0_ = l2 - u_;
}

void ElevatorSystem::physicsStep(float h) {
    const float deflY = machineFloorY_ + 0.35f;
    const float mC = carMass(), mW = cwMass_;
    const int nIntact = intactRopes();
    const float wRope = ropeKgPerM_ * kG;   // weight of a metre of one rope (N)
    // rope tensions. Each span (sheave -> car hitch, deflector -> counterweight hitch) is the elastic rope in series with its
    // hitch spring; it pulls, it never pushes. At the sheave the hanging weight of the span is added (that tension is what
    // the grooves see and where a rope is most loaded).
    const float d1 = sheaveY_ - (yCar_ + kCarHitch), d2 = deflY - (yCw_ + kCwHeight);
    float S1 = 0, S2 = 0, S1s = 0, S2s = 0;
    for (ElevatorRope& r : ropes_) {
        if (r.broken || machineFell_) { r.tCar = r.tCw = r.tSheave = 0; continue; }
        const float l1 = std::max(0.3f, l1_0_ - u_ + r.slack), l2 = std::max(0.3f, l2_0_ + u_ + r.slack);
        const float e1 = d1 - l1, e2 = d2 - l2;
        const float k1 = spanK(l1), k2 = spanK(l2);
        const float c1 = 2.0f * kRopeDamp * std::sqrt(k1 * mC / kRopes), c2 = 2.0f * kRopeDamp * std::sqrt(k2 * mW / kRopes);
        r.tCar = e1 > 0.0f ? std::max(0.0f, k1 * e1 + c1 * (vRope_ - vCar_)) : 0.0f;
        r.tCw = e2 > 0.0f ? std::max(0.0f, k2 * e2 + c2 * (-vCw_ - vRope_)) : 0.0f;
        const float sC = r.tCar + wRope * std::max(0.0f, d1), sW = r.tCw + wRope * std::max(0.0f, d2);
        r.tSheave = std::max(sC, sW);
        r.peak = std::max(r.peak, r.tSheave);
        if (r.tSheave > r.breakN) {
            r.broken = true;
            r.looseCar = sC >= sW;
            r.looseCw = !r.looseCar;
            char b[160];
            std::snprintf(b, sizeof(b), "rope %d BROKE at %.1f kN (breaking load %.1f kN) - %d ropes left", (int)(&r - ropes_.data()) + 1, r.tSheave / 1000.0f,
                          r.breakN / 1000.0f, intactRopes());
            say(b);
            sounds.push_back({"rope_snap", Vec3(carX_, yCar_ + kCarHitch, carZ_)});
            r.tCar = r.tCw = r.tSheave = 0;
            continue;
        }
        S1 += r.tCar;
        S2 += r.tCw;
        S1s += sC;
        S2s += sW;
    }
    sheaveCar_ = S1s;
    sheaveCw_ = S2s;
    // the machine: motor and brake on the sheave shaft; the ropes grip the grooves up to the capstan limit
    const float tauM = motorT_;
    const float ropeForce = S2s - S1s;   // along +u (rope moving towards the counterweight side, car going up)
    const float Jeff = J_ + kRopeOnSheave * sheaveR_ * sheaveR_;
    float tauB = 0.0f;
    if (brakeOn_ && brakeEnabled_) {
        // holds the sheave below a creep speed (static friction up to its rating), rubs above it
        const float free = tauM + sheaveR_ * ropeForce;
        if (std::fabs(omega_) < 0.02f && std::fabs(free) <= brakeMaxT_) tauB = -free - omega_ * Jeff / h;
        else tauB = -(omega_ >= 0 ? 1.0f : -1.0f) * brakeMaxT_ * 0.85f;
    }
    brakeT_ = tauB;
    const float Tlow = std::min(S1s, S2s);
    const float Fmax = (std::exp(kMuAlpha) - 1.0f) * Tlow + 50.0f;   // the most the grooves can pull on the rope
    if (nIntact == 0) slipping_ = false;
    if (!slipping_) {
        const float acc = (tauM + tauB + sheaveR_ * ropeForce) / Jeff;
        const float Fg = kRopeOnSheave * acc * sheaveR_ - ropeForce;   // the groove's pull on the rope that this needs
        if (std::fabs(Fg) > Fmax && nIntact > 0) {
            slipping_ = true;
            char b[160];
            std::snprintf(b, sizeof(b), "ropes SLIP on the traction sheave: tension ratio %.2f exceeds the traction limit %.2f", std::max(S1s, S2s) / std::max(1.0f, Tlow),
                          std::exp(kMuAlpha));
            say(b);
        } else {
            omega_ += acc * h;
            vRope_ = omega_ * sheaveR_;
        }
    }
    if (slipping_) {
        const float rel = vRope_ - omega_ * sheaveR_;
        const float Fk = 0.8f * Fmax * (std::fabs(rel) > 1e-4f ? (rel > 0 ? 1.0f : -1.0f) : (ropeForce > 0 ? 1.0f : -1.0f));   // kinetic, against the sliding
        vRope_ += (ropeForce - Fk) / kRopeOnSheave * h;
        omega_ += (tauM + tauB + sheaveR_ * Fk) / J_ * h;
        const float acc = (tauM + tauB + sheaveR_ * ropeForce) / Jeff;
        if (std::fabs(vRope_ - omega_ * sheaveR_) < 0.01f && std::fabs(kRopeOnSheave * acc * sheaveR_ - ropeForce) < Fmax) {
            slipping_ = false;
            vRope_ = omega_ * sheaveR_;
            say("ropes grip the sheave again");
        }
    }
    theta_ += omega_ * h;
    u_ += vRope_ * h;

    // compensating chains (car underside -> pit -> counterweight underside) balance the weight of the ropes as the car travels
    const float chainW = kRopes * wRope;
    S1 -= chainW * std::max(0.0f, yCar_ - pitY_);
    S2 -= chainW * std::max(0.0f, yCw_ - pitY_);

    // car: ropes, gravity, safety gear, buffer
    float F = S1 - mC * kG;
    carBufferF_ = 0.0f;
    const float bufTop = pitY_ + 0.6f;
    if (yCar_ < bufTop) {
        const float x = bufTop - yCar_;
        carBufferF_ = 1.4e5f * x + (vCar_ < 0 ? -2.6e4f * vCar_ : 0.0f);
        F += carBufferF_;
    }
    const int storey = std::clamp(currentFloor(), 0, (int)railOk_.size() - 1);
    railsBrokenAtCar_ = !railOk_.empty() && !railOk_[(size_t)storey];
    float vNew;
    if (safetyEngaged_ && !railsBrokenAtCar_) {
        // progressive safety gear: wedges on the rails, a friction force of about 1.6 g x the car's mass
        const float Fs = mC * kG * 1.6f;
        if (std::fabs(vCar_) < 0.01f && std::fabs(F) <= Fs) vNew = 0.0f;
        else vNew = vCar_ + (F - (vCar_ > 0 ? 1.0f : -1.0f) * Fs) / mC * h;
        if ((vCar_ < 0 && vNew > 0) || (vCar_ > 0 && vNew < 0)) vNew = 0.0f;
    } else {
        vNew = vCar_ + F / mC * h;
    }
    // hard stops: the pit floor (buffer bottomed out) and the machine-room floor
    if (yCar_ + vNew * h < pitY_ + 0.05f && vNew < 0) {
        impactSpeed_ = std::max(impactSpeed_, -vNew);
        vNew = 0.0f;
    }
    if (yCar_ + 2.0f * carHalf_.y + vNew * h > machineFloorY_ - 0.25f && vNew > 0) {
        impactSpeed_ = std::max(impactSpeed_, vNew);
        vNew = 0.0f;
    }
    if (carBufferF_ > 0.0f && vCar_ < -1.0f && yCar_ >= bufTop - 0.02f) sounds.push_back({"impact", carCentre()});
    accF_ += ((vNew - vCar_) / h - accF_) * std::min(1.0f, h / 0.05f);   // 50 ms average: what a passenger feels
    peakDecel_ = std::max(peakDecel_, std::fabs(accF_) / kG);
    vCar_ = vNew;
    yCar_ += vCar_ * h;
    // counterweight
    float Fw = S2 - mW * kG;
    cwBufferF_ = 0.0f;
    if (yCw_ < pitY_ + 0.5f) {
        const float x = pitY_ + 0.5f - yCw_;
        cwBufferF_ = 1.4e5f * x + (vCw_ < 0 ? -2.6e4f * vCw_ : 0.0f);
        Fw += cwBufferF_;
    }
    vCw_ += Fw / mW * h;
    if (yCw_ + vCw_ * h < pitY_ + 0.05f && vCw_ < 0) vCw_ = 0.0f;
    if (yCw_ + kCwHeight + vCw_ * h > deflY - 0.2f && vCw_ > 0) vCw_ = 0.0f;
    yCw_ += vCw_ * h;
}

// ---------------------------------------------------------------------------------------------- control
int ElevatorSystem::nextStop() {
    int f = currentFloor();
    const bool moving = dir_ != 0 && (state_ == State::Moving || state_ == State::Approaching || state_ == State::Leveling);
    if (moving) {
        // the next floor the car can still stop at, given its speed
        const float stopDist = 0.5f * vCar_ * vCar_ / (0.75f * accel_) + 0.3f;
        f = dir_ > 0 ? floors() - 1 : 0;
        for (int i = 0; i < floors(); ++i) {
            const int k = dir_ > 0 ? i : floors() - 1 - i;
            if ((landingY_[(size_t)k] - yCar_) * (float)dir_ >= stopDist) { f = k; break; }
        }
    }
    std::string calls;
    for (uint8_t c : calls_) calls += c ? '1' : '0';
    if (scripts_ && scripts_->ok()) {
        std::vector<ScriptHost::Val> r;
        if (scripts_->call("Elevator", "next_stop", {{"floor", ScriptHost::Val::num(f)}, {"direction", ScriptHost::Val::num(dir_)}, {"moving", ScriptHost::Val::boolean(moving)},
                                                       {"calls", ScriptHost::Val::str(calls)}, {"floors", ScriptHost::Val::num(floors())}}, r) &&
            !r.empty()) {
            // a script's answer is only taken if it is a floor that exists (and is called) or "none"; anything else - a
            // 1-based floor, NaN, a string - falls through to the native dispatcher
            if (r[0].t == ScriptHost::Val::Num && std::isfinite(r[0].n)) {
                const double n = r[0].n;
                if (n < 0.0) return -1;
                if (n == std::floor(n) && n < floors() && calls_[(size_t)n]) return (int)n;
            } else if (r[0].t == ScriptHost::Val::Nil) {
                return -1;
            }
        }
    }
    int best = -1, bd = 1 << 30;   // native fallback: nearest call
    for (int i = 0; i < floors(); ++i)
        if (calls_[(size_t)i] && std::abs(i - f) < bd) { bd = std::abs(i - f); best = i; }
    return best;
}

bool ElevatorSystem::playerInsideCar(const Vec3& feet) const {
    return feet.x > carX_ - carHalf_.x && feet.x < carX_ + carHalf_.x && feet.z > carZ_ - carHalf_.z && feet.z < carZ_ + carHalf_.z &&
           feet.y > yCar_ - 0.2f && feet.y < yCar_ + 1.0f;
}

bool ElevatorSystem::landingObstructed(int floor, const Vec3& feet) const {
    if (doorTestBlock_) return true;
    if (floor < 0 || floor >= floors()) return false;
    // someone standing in the doorway between the landing and the car
    const bool inDoorway = feet.x > doorX_ - 0.45f && feet.x < carX_ - carHalf_.x + 0.35f && feet.z > doorZ0_ - 0.05f && feet.z < doorZ1_ + 0.05f &&
                           std::fabs(feet.y - landingY_[(size_t)floor]) < 1.0f;
    const Door* d = doors_.door(landingDoors_[(size_t)floor]);
    return inDoorway || (d && d->blocked);
}

void ElevatorSystem::doorsStep(float dt, const Vec3& feet) {
    const int f = currentFloor();
    const bool level = std::fabs(yCar_ - landingY_[(size_t)f]) < 0.02f && std::fabs(vCar_) < 0.05f;
    bool wantOpen = false;
    switch (state_) {
        case State::DoorOpening: case State::Boarding: case State::DoorOpeningAtDest: wantOpen = level; break;
        case State::Fault: case State::EmergencyStop: {
            // a fault leaves open doors open; doors released in an emergency open within 0.3 m of the sill
            const bool nearSill = std::fabs(yCar_ - landingY_[(size_t)f]) < 0.3f && std::fabs(vCar_) < 0.05f;
            wantOpen = (level && carDoor_ > 0.02f) || (doorsReleased_ && nearSill);
            break;
        }
        default: wantOpen = false; break;
    }
    if (state_ == State::DoorClosing && landingObstructed(f, feet)) {
        say("door obstructed - reopening");
        state_ = State::DoorOpening;
        stateT_ = 0;
        wantOpen = true;
    }
    const float sp = carDoorMax_ / 1.3f;
    carDoor_ = wantOpen ? std::min(carDoorMax_, carDoor_ + sp * dt) : std::max(0.0f, carDoor_ - sp * dt);
    for (int i = 0; i < floors(); ++i) doors_.command(landingDoors_[(size_t)i], wantOpen && i == f);
}

void ElevatorSystem::control(float dt, const Vec3& feet) {
    stateT_ += dt;
    const int f = currentFloor();
    // the motor: a speed profile on the way to the target, levelling slowly at the floor
    auto drive = [&](float vTarget) {
        // the drive ramps its speed command at the rated acceleration (a smooth start and stop), then a speed loop with
        // load-torque feed-forward (the out-of-balance load it measures on the sheave)
        // S-curve: the commanded acceleration itself changes at a limited jerk (1.2 m/s^3), as lift drives do for comfort
        const float aWant = std::clamp((vTarget - vCmd_) * 3.0f, -accel_, accel_);
        aCmd_ += std::clamp(aWant - aCmd_, -1.2f * dt, 1.2f * dt);
        vCmd_ += aCmd_ * dt;
        const float wT = vCmd_ / sheaveR_;
        const float ff = sheaveR_ * (sheaveCar_ - sheaveCw_);
        const float t = ff + 2400.0f * (wT - omega_);
        motorT_ = ((power_ || rescue_) && !motorFailed_) ? std::clamp(t, -motorMaxT_, motorMaxT_) : 0.0f;
    };
    // safety chain: governor, overspeed up, interlocks, structure
    const float over = 1.15f * rated_;
    if (vCar_ < -over && !governorTripped_) {
        governorTripped_ = true;
        if (safetyEnabled_) safetyEngaged_ = true;
        sounds.push_back({"governor", carCentre()});
        say(std::string("governor TRIPPED at ") + std::to_string(-vCar_).substr(0, 4) + " m/s down" + (safetyEnabled_ ? " - safety gear engaged" : " - safety gear DISABLED"));
        enterFault("overspeed (governor tripped)");
    }
    if (vCar_ > over && state_ != State::Fault) enterFault("ascending car overspeed");
    if (!power_ && state_ != State::Fault && state_ != State::EmergencyStop) enterFault("power lost");
    if (railsBrokenAtCar_ && std::fabs(vCar_) > 0.05f && state_ != State::Fault) enterFault("guide rails damaged at the car");
    if (machineFell_ && state_ != State::Fault) enterFault("traction machine lost its support");
    if (motorFailed_ && (state_ == State::Moving || state_ == State::Approaching || state_ == State::Leveling)) enterFault("traction motor failed");
    const bool moving = state_ == State::Moving || state_ == State::Approaching || state_ == State::Leveling;
    if (moving && !doorsClosed()) enterFault("door interlock opened while moving", true);

    const bool faulted = state_ == State::Fault || state_ == State::EmergencyStop;
    if (faulted && rescue_) {
        // a rescue run (the alarm answered): the drive, on its battery, takes the car at levelling speed to the nearest
        // landing; there the doors are released and the car stays out of service
        if (safetyEngaged_ || intactRopes() < (int)ropes_.size() || motorFailed_) { rescue_ = false; }
        else {
            brakeOn_ = false;
            const float dist = landingY_[(size_t)rescueFloor_] - yCar_;
            drive(std::clamp(dist * 1.5f, -0.3f, 0.3f));
            if (std::fabs(dist) < 0.006f && std::fabs(vCar_) < 0.03f) {
                rescue_ = false;
                doorsReleased_ = true;
                say("rescue run: the car is at floor " + std::to_string(rescueFloor_) + ", doors released");
            }
            return;
        }
    }
    if (faulted) {
        motorT_ = 0.0f;
        vCmd_ = aCmd_ = 0.0f;
        brakeOn_ = true;
        dir_ = 0;
        return;
    }
    switch (state_) {
        case State::Idle: {
            brakeOn_ = true;
            motorT_ = 0.0f;
            // (dir_ still holds the last direction of travel: collective control carries on that way while calls lie ahead)
            const int n = nextStop();
            if (n < 0) { dir_ = 0; break; }
            if (n == f && std::fabs(yCar_ - landingY_[(size_t)f]) < 0.02f) {
                calls_[(size_t)f] = 0;
                state_ = State::DoorOpening;
                stateT_ = 0;
            } else if (doorsClosed()) {
                targetFloor_ = n;
                dir_ = landingY_[(size_t)n] > yCar_ ? 1 : -1;
                state_ = State::Moving;
                stateT_ = 0;
                sounds.push_back({"lift_start", Vec3(sheaveX_, sheaveY_, sheaveZ_)});
                say(std::string("moving ") + (dir_ > 0 ? "up" : "down") + " to floor " + std::to_string(n));
            } else {
                state_ = State::DoorClosing;
                stateT_ = 0;
            }
            break;
        }
        case State::DoorOpening:
        case State::DoorOpeningAtDest:
            brakeOn_ = true;
            motorT_ = 0;
            if (carDoor_ >= carDoorMax_ - 0.01f) {
                state_ = State::Boarding;
                stateT_ = 0;
                dwell_ = 3.0f;
                if (scripts_ && scripts_->ok()) {
                    std::vector<ScriptHost::Val> r;
                    if (scripts_->call("Elevator", "dwell", {{"floor", ScriptHost::Val::num(f)}}, r) && !r.empty() && r[0].t == ScriptHost::Val::Num && std::isfinite(r[0].n))
                        dwell_ = std::clamp((float)r[0].n, 1.0f, 30.0f);
                }
            }
            break;
        case State::Boarding:
            brakeOn_ = true;
            if (calls_[(size_t)f]) { calls_[(size_t)f] = 0; stateT_ = 0; }   // pressed again: hold the doors
            if (landingObstructed(f, feet)) stateT_ = 0;
            if (stateT_ > dwell_) { state_ = State::DoorClosing; stateT_ = 0; }
            break;
        case State::DoorClosing:
            brakeOn_ = true;
            if (doorsClosed()) { state_ = State::Idle; stateT_ = 0; }
            break;
        case State::Moving:
        case State::Approaching:
        case State::Leveling: {
            brakeOn_ = false;
            if (targetFloor_ < 0) { state_ = State::Idle; break; }
            // a better call on the way (the dispatcher may change its mind)
            const int n = nextStop();
            if (n >= 0 && n != targetFloor_) {
                // only a call short of the current target that the car can still stop at (a call further on waits its turn)
                const float stopDist = 0.5f * vCar_ * vCar_ / (0.75f * accel_) + 0.3f;
                const float dn = (landingY_[(size_t)n] - yCar_) * (float)dir_, dt0 = (landingY_[(size_t)targetFloor_] - yCar_) * (float)dir_;
                if (dn > stopDist && dn < dt0 && state_ == State::Moving) targetFloor_ = n;
            }
            const float dist = landingY_[(size_t)targetFloor_] - yCar_;
            const float ad = std::fabs(dist);
            float vT;
            // the states only move forward: Moving -> Approaching (the slow-down) -> Leveling (the last few centimetres)
            if (state_ != State::Leveling && ad > 0.30f) {
                // braking curve: the speed from which the drive can still stop in the distance left, at 75 % of the rated
                // deceleration and with the jerk limit (the deceleration itself needs a / j seconds to build up), ending in
                // a slow levelling approach for the last 0.3 m
                const float aB = 0.75f * accel_, jk = 1.2f;
                const float D = std::max(0.0f, ad - 0.30f);
                const float c = aB / (2.0f * jk);
                vT = std::min(rated_, aB * (-c + std::sqrt(c * c + 2.0f * D / aB)) + 0.10f);
                const float vc = std::fabs(vCmd_);
                if (state_ == State::Moving && ad <= vc * vc / (2.0f * aB) + vc * c + 0.6f) state_ = State::Approaching;
                vT *= dist > 0 ? 1.0f : -1.0f;
            } else {
                state_ = State::Leveling;
                vT = std::clamp(dist * 1.5f, -0.15f, 0.15f);
            }
            drive(vT);
            if (ad < 0.006f && std::fabs(vCar_) < 0.03f) {
                vCmd_ = aCmd_ = 0.0f;
                state_ = State::Stopped;
                stateT_ = 0;
                brakeOn_ = true;
                motorT_ = 0;
                calls_[(size_t)targetFloor_] = 0;
                sounds.push_back({"lift_chime", carCentre()});
                say("arrived at floor " + std::to_string(targetFloor_) + " (levelled to " + std::to_string((int)std::lround(ad * 1000.0f)) + " mm)");
            }
            if (stateT_ > 90.0f) enterFault("travel time exceeded (car not moving as commanded)");
            break;
        }
        case State::Stopped:
            brakeOn_ = true;
            motorT_ = 0;
            if (stateT_ > 0.3f) { state_ = State::DoorOpeningAtDest; stateT_ = 0; }
            break;
        default: break;
    }
}

void ElevatorSystem::checkStructure() {
    // guide rails: anchored in the shaft's side walls on every storey (sample the wall where the rail brackets are)
    bool anyRail = false;
    for (int s = 0; s < floors(); ++s) {
        const float y = landingY_[(size_t)s] + 1.2f;
        int ok = 0;
        for (float z : {shaftMin_.z - 0.06f, shaftMax_.z + 0.06f})
            for (float dx : {-0.4f, 0.0f, 0.4f})
                ok += world_.get((int)std::floor((carX_ + dx) / VS), (int)std::floor(y / VS), (int)std::floor(z / VS)) != 0;
        const int was = railOk_[(size_t)s];
        railOk_[(size_t)s] = ok >= 3 ? 1 : 0;
        if (was && !railOk_[(size_t)s]) { say("guide rail brackets torn out at floor " + std::to_string(s)); anyRail = true; }
    }
    // the machine-room floor under the machine
    if (!machineFell_) {
        int ok = 0, n = 0;
        for (float dx = -0.6f; dx <= 0.61f; dx += 0.3f)
            for (float dz = -0.6f; dz <= 0.61f; dz += 0.3f) {
                ++n;
                ok += world_.get((int)std::floor((sheaveX_ + 0.6f + dx) / VS), (int)std::floor((machineFloorY_ - 0.1f) / VS), (int)std::floor((sheaveZ_ + dz) / VS)) != 0;
            }
        if (ok * 2 < n) {
            machineFell_ = true;
            say("the machine-room floor under the traction machine is gone: the machine falls, every rope goes slack");
        }
    }
    if (anyRail) shaftDamaged_ = true;
    if (machineFell_) shaftDamaged_ = true;
    for (int f = 0; f < floors(); ++f)
        if (const Door* d = doors_.door(landingDoors_[(size_t)f]))
            if (d->broken) {
                if (!landingBroken_) say("landing door of floor " + std::to_string(f) + " destroyed: the shaft is open");
                landingBroken_ = shaftDamaged_ = true;
                // the door interlock can never close again: out of service (and not an endless wait for the doors)
                if (state_ != State::Fault && state_ != State::EmergencyStop) enterFault("landing door of floor " + std::to_string(f) + " destroyed");
            }
}

void ElevatorSystem::update(float dt, const Vec3& feet, bool allowPlayer) {
    if (!installed_ || dt <= 0.0f) return;
    t_ += dt;
    if (scripts_) scripts_->now = t_;
    playerIn_ = allowPlayer && playerInsideCar(feet);
    checkT_ -= dt;
    if (checkT_ <= 0.0f) { checkT_ = 0.5f; checkStructure(); }
    // a scripted developer test
    if (!test_.empty() && scripts_ && scripts_->ok()) {
        testT_ += dt;
        const std::string step = scripts_->callStr("Mechanism", "sequence", {{"test", ScriptHost::Val::str(test_)}, {"time", ScriptHost::Val::num(testT_)}, {"prev", ScriptHost::Val::num(testPrev_)}});
        testPrev_ = testT_;
        size_t p = 0;
        while (p < step.size()) {
            size_t q = step.find(';', p);
            const std::string a = step.substr(p, q == std::string::npos ? std::string::npos : q - p);
            p = q == std::string::npos ? step.size() : q + 1;
            if (a.rfind("break_rope:", 0) == 0) breakRope(std::atoi(a.c_str() + 11) - 1);
            else if (a == "break_all") breakAll();
            else if (a == "safety_off") { safetyEnabled_ = false; say("safety gear disabled (test)"); }
            else if (a == "safety_on") safetyEnabled_ = true;
            else if (a == "brake_off") { brakeEnabled_ = false; say("brake disabled (test)"); }
            else if (a == "brake_on") brakeEnabled_ = true;
            else if (a == "motor_fail") { motorFailed_ = true; say("traction motor failed (test)"); }
            else if (a == "power_loss") { power_ = false; say("mains power lost (test)"); }
            else if (a == "estop") emergencyStop();
            else if (a.rfind("goto:", 0) == 0) selectFloor(std::atoi(a.c_str() + 5));
            else if (a == "done") { say("test " + test_ + " finished"); test_.clear(); }
        }
    }
    control(dt, feet);
    doorsStep(dt, feet);
    // the machine and the ropes, in small steps
    const int n = std::max(1, (int)std::ceil(dt / kSub));
    const float h = dt / (float)n;
    for (int i = 0; i < n; ++i) physicsStep(h);
    // something in the shaft in the car's way: it stops on it
    {
        const float probe = vCar_ < 0 ? yCar_ - 0.08f : yCar_ + 2.0f * carHalf_.y + 0.08f;
        int hits = 0;
        for (float dx : {-0.5f, 0.0f, 0.5f})
            for (float dz : {-0.6f, 0.0f, 0.6f})
                hits += world_.get((int)std::floor((carX_ + dx) / VS), (int)std::floor(probe / VS), (int)std::floor((carZ_ + dz) / VS)) != 0;
        if (hits >= 2 && std::fabs(vCar_) > 0.05f && probe > pitY_ + 0.2f) {
            impactSpeed_ = std::max(impactSpeed_, std::fabs(vCar_));
            sounds.push_back({"impact", carCentre()});
            say(std::string("car struck an obstruction in the shaft at ") + std::to_string(std::fabs(vCar_)).substr(0, 4) + " m/s");
            vCar_ = 0.0f;
            enterFault("obstruction in the shaft");
        }
    }
    ropeVisuals(dt);
    moveBodies(dt);
}

void ElevatorSystem::moveBodies(float dt) {
    auto& bi = phys_.bi();
    if (!carBody_.IsInvalid()) bi.MoveKinematic(carBody_, toJR(carCentre()), JPH::Quat::sIdentity(), dt);
    if (!carDoorBody_.IsInvalid())
        bi.MoveKinematic(carDoorBody_, toJR(carCentre() + Vec3(-carHalf_.x - 0.03f, -0.15f, -carDoor_)), JPH::Quat::sIdentity(), dt);
    if (!cwBody_.IsInvalid()) bi.MoveKinematic(cwBody_, toJR(Vec3(cwX_, yCw_ + 0.5f * kCwHeight, cwZ_)), JPH::Quat::sIdentity(), dt);
}

void ElevatorSystem::ropeVisuals(float dt) {
    const float deflY = machineFloorY_ + 0.35f;
    for (int i = 0; i < (int)ropes_.size(); ++i) {
        ElevatorRope& r = ropes_[(size_t)i];
        const float dz = (i - 2.5f) * 0.075f;
        const Vec3 topC(sheaveX_ - sheaveR_, sheaveY_, sheaveZ_ + dz), hitchC(carX_, yCar_ + kCarHitch, carZ_ + dz);
        const Vec3 topW(deflX_ + deflR_, deflY, sheaveZ_ + dz), hitchW(cwX_, yCw_ + kCwHeight, cwZ_ + dz);
        auto sim = [&](std::vector<Vec3>& p, std::vector<Vec3>& pp, const Vec3& a, const Vec3& b, float restTotal, bool pinB) {
            if (p.size() != (size_t)kChain) {
                p.resize(kChain); pp.resize(kChain);
                for (int k = 0; k < kChain; ++k) p[(size_t)k] = pp[(size_t)k] = lerp(a, b, (float)k / (kChain - 1));
            }
            const float rest = std::max(0.01f, restTotal / (kChain - 1));
            for (int k = 1; k < kChain; ++k) {   // verlet with air damping and gravity
                Vec3& x = p[(size_t)k];
                const Vec3 v = (x - pp[(size_t)k]) * 0.985f;
                pp[(size_t)k] = x;
                x = x + v + Vec3(0, -kG, 0) * (dt * dt);
            }
            p[0] = a;
            if (pinB) p[(size_t)kChain - 1] = b;
            for (int it = 0; it < 12; ++it) {
                for (int k = 0; k + 1 < kChain; ++k) {
                    Vec3& x0 = p[(size_t)k];
                    Vec3& x1 = p[(size_t)k + 1];
                    const Vec3 d = x1 - x0;
                    const float l = length(d);
                    if (l < 1e-5f || l <= rest) continue;   // a rope does not resist compression: it folds
                    const Vec3 corr = d * ((l - rest) / l);
                    const bool f0 = k == 0, f1 = (k + 1 == kChain - 1) && pinB;
                    if (f0 && f1) continue;
                    if (f0) x1 = x1 - corr;
                    else if (f1) x0 = x0 + corr;
                    else { x0 = x0 + corr * 0.5f; x1 = x1 - corr * 0.5f; }
                }
                p[0] = a;
                if (pinB) p[(size_t)kChain - 1] = b;
            }
            // keep a loose end inside the shaft
            for (Vec3& x : p) {
                x.x = std::clamp(x.x, shaftMin_.x + 0.05f, shaftMax_.x - 0.05f);
                x.z = std::clamp(x.z, shaftMin_.z + 0.05f, shaftMax_.z - 0.05f);
                x.y = std::max(x.y, pitY_ + 0.02f);
            }
        };
        const float l1 = std::max(0.3f, l1_0_ - u_ + r.slack), l2 = std::max(0.3f, l2_0_ + u_ + r.slack);
        sim(r.pc, r.pcPrev, topC, hitchC, r.broken ? l1 + 0.6f : l1, !(r.broken && r.looseCar) && !machineFell_);
        sim(r.pw, r.pwPrev, topW, hitchW, r.broken ? l2 + 0.6f : l2, !(r.broken && r.looseCw) && !machineFell_);
    }
}

// ---------------------------------------------------------------------------------------------- interaction
bool ElevatorSystem::target(const Vec3& eye, const Vec3& fwd, Target& out) const {
    if (!installed_) return false;
    const Vec3 feet = eye - Vec3(0, 1.6f, 0);
    const int cf = currentFloor();
    const bool faulted = state_ == State::Fault || state_ == State::EmergencyStop;
    auto prompt = [&](const char* what, int floor) {
        std::string s;
        if (scripts_ && scripts_->ok())
            s = scripts_->callStr("Prompt", "text", {{"what", ScriptHost::Val::str(what)}, {"here", ScriptHost::Val::boolean(floor == cf && std::fabs(yCar_ - landingY_[(size_t)floor]) < 0.05f)},
                                                     {"doors_open", ScriptHost::Val::boolean(carDoor_ > carDoorMax_ * 0.8f)}, {"called", ScriptHost::Val::boolean(floor >= 0 && calls_[(size_t)floor])},
                                                     {"fault", ScriptHost::Val::boolean(faulted)}, {"floor", ScriptHost::Val::num(floor)}});
        return s;
    };
    // inside the car: the operating panel (on the front wall, right of the door), the button under the crosshair
    if (playerInsideCar(feet)) {
        const float px = carX_ - carHalf_.x + 0.06f;   // panel plane (x)
        if (fwd.x < -0.2f) {
            const float t = (px - eye.x) / fwd.x;
            if (t > 0.0f && t < 1.6f) {
                const Vec3 hp = eye + fwd * t;
                // buttons: 4 columns x 5 rows on a 0.28 x 0.5 m plate centred at z = carZ + 0.62, y = car floor + 1.15
                const float z0 = carZ_ + 0.62f - 0.14f, y0 = yCar_ + 1.15f + 0.25f;
                const int col = (int)std::floor((hp.z - z0) / 0.07f), row = (int)std::floor((y0 - hp.y) / 0.1f);
                if (col >= 0 && col < 4 && row >= 0 && row < 5) {
                    const int floor = row * 4 + col;
                    if (floor < floors()) {
                        out.kind = 2;
                        out.floor = floor;
                        out.dist = t;
                        std::string label = floor == 0 ? "G" : std::to_string(floor);
                        if (scripts_ && scripts_->ok()) { std::string l = scripts_->callStr("Button", "label", {{"floor", ScriptHost::Val::num(floor)}}); if (!l.empty()) label = l; }
                        out.prompt = faulted ? prompt("cabin", floor) : "Select Floor " + label;
                        if (out.prompt.empty()) out.prompt = "Select Floor " + label;
                        return true;
                    }
                }
            }
        }
        return false;
    }
    // at a landing: within reach of the opening, on the corridor side
    for (int f = 0; f < floors(); ++f) {
        const float y = landingY_[(size_t)f];
        if (std::fabs(feet.y - y) > 1.2f) continue;
        const Vec3 btn(doorX_ - 0.05f, y + 1.1f, doorZ1_ + 0.3f);
        const Vec3 mid(doorX_, y + 1.2f, 0.5f * (doorZ0_ + doorZ1_));
        const float d = std::min(length(btn - eye), length(mid - eye));
        if (d > 2.4f || eye.x > doorX_ + 0.6f) continue;
        Vec3 to = mid - eye;
        if (dot(normalize(to), fwd) < 0.35f && dot(normalize(btn - eye), fwd) < 0.35f) continue;
        out.kind = 1;
        out.floor = f;
        out.dist = d;
        out.prompt = prompt("landing", f);
        if (out.prompt.empty()) out.prompt = faulted ? "Elevator Out of Service" : "Call Elevator";
        return true;
    }
    // the machine room
    const Vec3 mc(sheaveX_ + 0.6f, machineFloorY_ + 0.8f, sheaveZ_);
    if (length(mc - eye) < 2.6f && dot(normalize(mc - eye), fwd) > 0.4f) {
        out.kind = 3;
        out.floor = -1;
        out.dist = length(mc - eye);
        out.prompt = prompt("machine", -1);
        if (out.prompt.empty()) out.prompt = "Inspect Machinery";
        return true;
    }
    return false;
}

std::string ElevatorSystem::use(const Target& t, std::string& msg) {
    const bool faulted = state_ == State::Fault || state_ == State::EmergencyStop;
    if (t.kind == 1) {
        if (faulted) { msg = "Elevator out of service: " + fault_; return "door_locked"; }
        callAt(t.floor);
        msg = "Elevator called.";
        return "button";
    }
    if (t.kind == 2) {
        if (faulted) {
            // nobody stays trapped: at a landing the doors are released; between floors the alarm brings a rescue run when
            // the machine can still drive the car; when it cannot (ropes gone, safety gear set, machine or motor lost) the
            // way out is the roof hatch
            const int f = currentFloor();
            const Door* ld = doors_.door(landingDoors_[(size_t)f]);
            if (std::fabs(yCar_ - landingY_[(size_t)f]) < 0.25f) {
                doorsReleased_ = true;
                msg = "Emergency door release: the doors open. (" + fault_ + ")";
                return "alarm";
            }
            if (state_ == State::Fault && !safetyEngaged_ && !machineFell_ && !motorFailed_ && !railsBrokenAtCar_ && intactRopes() == (int)ropes_.size() && !(ld && ld->broken)) {
                rescue_ = true;
                rescueFloor_ = f;
                msg = "Alarm answered: rescue run to floor " + std::string(f == 0 ? "G" : std::to_string(f)) + " at 0.3 m/s. (" + fault_ + ")";
                say("rescue run started to floor " + std::to_string(f));
                return "alarm";
            }
            if (state_ == State::EmergencyStop) { msg = "Emergency stop: the car stays here until it is reset."; return "alarm"; }
            msg = "Stuck between floors (" + fault_ + "): you climb out through the roof hatch.";
            return "hatch";
        }
        selectFloor(t.floor);
        msg = std::string("Floor ") + (t.floor == 0 ? "G" : std::to_string(t.floor)) + " selected.";
        return "button";
    }
    if (t.kind == 3) {
        char b[256];
        std::snprintf(b, sizeof(b), "Traction machine: %s, car %.2f m/s, sheave %.0f rpm, motor %.0f N m, brake %s, %d of %zu ropes, governor %s",
                      stateName(state_), vCar_, omega_ * 60.0f / 6.2831853f, motorT_, brakeOn_ && brakeEnabled_ ? "applied" : "released", intactRopes(), ropes_.size(),
                      governorTripped_ ? "TRIPPED" : "set");
        msg = b;
        return "";
    }
    return "";
}

bool ElevatorSystem::runTest(const std::string& name) {
    if (!scripts_ || !scripts_->ok()) return false;
    test_ = name;
    testT_ = 0.0f;
    testPrev_ = -1.0f;
    say("test " + name + " started");
    return true;
}

// ---------------------------------------------------------------------------------------------- drawing
void ElevatorSystem::draw(FrameData& f, const Vec3& cam) const {
    if (!installed_ || length(Vec3(carX_, cam.y, carZ_) - cam) > 160.0f) return;
    const uint32_t steel = rgbaf(0.62f, 0.64f, 0.66f), dark = rgbaf(0.16f, 0.17f, 0.19f), rail = rgbaf(0.30f, 0.31f, 0.33f);
    const uint32_t panelC = rgbaf(0.22f, 0.23f, 0.25f), wood = rgbaf(0.55f, 0.42f, 0.30f), red = rgbaf(0.75f, 0.12f, 0.10f), yellow = rgbaf(0.85f, 0.70f, 0.12f);
    const Vec3 c = carCentre();
    const Vec3 h = carHalf_;
    const Quat I;
    // car body: floor, roof, walls (brushed steel inside), the front wall either side of the door
    f.cubes.push_back({c + Vec3(0, -h.y - 0.05f, 0), I, Vec3(h.x, 0.05f, h.z), rgbaf(0.30f, 0.30f, 0.32f), 0});
    f.cubes.push_back({c + Vec3(0, h.y - 0.05f, 0), I, Vec3(h.x, 0.05f, h.z), steel, 0});
    f.cubes.push_back({c + Vec3(h.x - 0.03f, 0, 0), I, Vec3(0.03f, h.y, h.z), steel, 0});
    f.cubes.push_back({c + Vec3(0, 0, h.z - 0.03f), I, Vec3(h.x, h.y, 0.03f), steel, 0});
    f.cubes.push_back({c + Vec3(0, 0, -h.z + 0.03f), I, Vec3(h.x, h.y, 0.03f), steel, 0});
    const float open = 0.45f, side = 0.5f * (h.z - open);
    f.cubes.push_back({c + Vec3(-h.x + 0.03f, 0, h.z - side), I, Vec3(0.03f, h.y, side), steel, 0});
    f.cubes.push_back({c + Vec3(-h.x + 0.03f, 0, -h.z + side), I, Vec3(0.03f, h.y, side), steel, 0});
    f.cubes.push_back({c + Vec3(-h.x + 0.03f, h.y - 0.18f, 0), I, Vec3(0.03f, 0.18f, open), steel, 0});
    // handrails, a ceiling light, the floor finish
    f.cubes.push_back({c + Vec3(h.x - 0.09f, -h.y + 0.95f, 0), I, Vec3(0.02f, 0.02f, h.z - 0.15f), wood, 0});
    f.cubes.push_back({c + Vec3(0, -h.y + 0.95f, h.z - 0.09f), I, Vec3(h.x - 0.15f, 0.02f, 0.02f), wood, 0});
    f.cubes.push_back({c + Vec3(0, -h.y + 0.95f, -h.z + 0.09f), I, Vec3(h.x - 0.15f, 0.02f, 0.02f), wood, 0});
    const bool lit = power_ && !machineFell_;
    f.cubes.push_back({c + Vec3(0, h.y - 0.11f, 0), I, Vec3(0.45f, 0.01f, 0.45f), lit ? rgbaf(1.0f, 0.97f, 0.88f) : dark, lit ? 1u : 0u});
    // the operating panel with its buttons (lit = registered), the indicator over the door
    const Vec3 pc(c.x - h.x + 0.065f, yCar_ + 1.15f, carZ_ + 0.62f);
    f.cubes.push_back({pc, I, Vec3(0.01f, 0.30f, 0.16f), panelC, 0});
    for (int fl = 0; fl < floors(); ++fl) {
        const int row = fl / 4, col = fl % 4;
        const Vec3 bp(pc.x + 0.012f, yCar_ + 1.15f + 0.25f - 0.1f * row - 0.05f, carZ_ + 0.62f - 0.14f + 0.07f * col + 0.035f);
        bool lamp = calls_[(size_t)fl] != 0;
        if (scripts_ && scripts_->ok()) {
            std::vector<ScriptHost::Val> r;
            if (const_cast<ScriptHost*>(scripts_)->call("Button", "lamp", {{"floor", ScriptHost::Val::num(fl)}, {"registered", ScriptHost::Val::boolean(lamp)}}, r) && !r.empty() && r[0].t == ScriptHost::Val::Bool)
                lamp = r[0].b;
        }
        f.cubes.push_back({bp, I, Vec3(0.008f, 0.022f, 0.022f), lamp ? rgbaf(1.0f, 0.65f, 0.15f) : rgbaf(0.55f, 0.56f, 0.58f), lamp ? 1u : 0u});
    }
    f.cubes.push_back({pc + Vec3(0.012f, -0.25f, 0.0f), I, Vec3(0.008f, 0.025f, 0.05f), red, 0});                       // alarm / stop
    f.cubes.push_back({c + Vec3(-h.x + 0.065f, h.y - 0.25f, 0), I, Vec3(0.01f, 0.05f, 0.14f), dark, 0});                // indicator (text on the HUD)
    f.cubes.push_back({c + Vec3(-h.x + 0.075f, h.y - 0.25f, 0), I, Vec3(0.004f, 0.03f, 0.10f), lit ? rgbaf(1.0f, 0.35f, 0.1f) : dark, lit ? 1u : 0u});
    // car door, frame (stiles, crosshead, plank), the rope hitch
    f.cubes.push_back({c + Vec3(-h.x - 0.03f, -0.15f, -carDoor_), I, Vec3(0.02f, h.y - 0.2f, open), steel, 0});
    f.cubes.push_back({c + Vec3(0, 0, h.z + 0.06f), I, Vec3(0.06f, h.y + 0.12f, 0.04f), dark, 0});
    f.cubes.push_back({c + Vec3(0, 0, -h.z - 0.06f), I, Vec3(0.06f, h.y + 0.12f, 0.04f), dark, 0});
    f.cubes.push_back({c + Vec3(0, h.y + 0.12f, 0), I, Vec3(0.08f, 0.08f, h.z + 0.1f), dark, 0});
    f.cubes.push_back({c + Vec3(0, -h.y - 0.16f, 0), I, Vec3(0.08f, 0.06f, h.z + 0.1f), dark, 0});
    f.cubes.push_back({Vec3(carX_, yCar_ + kCarHitch - 0.05f, carZ_), I, Vec3(0.12f, 0.03f, 0.25f), yellow, 0});
    // safety gear wedges on the rails (red while engaged)
    for (float s : {1.0f, -1.0f})
        f.cubes.push_back({c + Vec3(0, -h.y + 0.05f, s * (h.z + 0.14f)), I, Vec3(0.05f, 0.08f, 0.04f), safetyEngaged_ ? red : dark, safetyEngaged_ ? 1u : 0u});
    // guide rails (car and counterweight), full height of the shaft
    const float y0 = pitY_, y1 = machineFloorY_;
    for (float s : {1.0f, -1.0f}) {
        f.cubes.push_back({Vec3(carX_, 0.5f * (y0 + y1), carZ_ + s * (h.z + 0.2f)), I, Vec3(0.04f, 0.5f * (y1 - y0), 0.03f), rail, 0});
        f.cubes.push_back({Vec3(cwX_, 0.5f * (y0 + y1), cwZ_ + s * 0.62f), I, Vec3(0.03f, 0.5f * (y1 - y0), 0.025f), rail, 0});
    }
    // counterweight: frame and filler weights
    const Vec3 wc(cwX_, yCw_ + 0.5f * kCwHeight, cwZ_);
    f.cubes.push_back({wc, I, Vec3(0.16f, 0.5f * kCwHeight, 0.55f), dark, 0});
    for (int k = 0; k < 9; ++k)
        f.cubes.push_back({Vec3(cwX_, yCw_ + 0.25f + 0.26f * k, cwZ_), I, Vec3(0.13f, 0.11f, 0.5f), rgbaf(0.36f, 0.33f, 0.30f), 0});
    // pit buffers
    for (float bz : {carZ_, cwZ_ + 0.0f}) {
        const float bx = bz == carZ_ ? carX_ : cwX_;
        const float comp = bx == carX_ ? std::clamp(pitY_ + 0.6f - yCar_, 0.0f, 0.5f) : std::clamp(pitY_ + 0.5f - yCw_, 0.0f, 0.4f);
        const float top = (bx == carX_ ? 0.6f : 0.5f) - comp;
        f.cubes.push_back({Vec3(bx, pitY_ + 0.5f * top, bz), I, Vec3(0.09f, 0.5f * top, 0.09f), yellow, 0});
    }
    // the machine room: bedplate, motor, brake, traction sheave, deflector sheave, controller cabinet, governor
    const float my = machineFloorY_;
    if (!machineFell_) {
        f.cubes.push_back({Vec3(sheaveX_ + 0.4f, my + 0.1f, sheaveZ_), I, Vec3(0.9f, 0.1f, 0.6f), dark, 0});
        f.cubes.push_back({Vec3(sheaveX_ + 0.4f, sheaveY_, sheaveZ_ + 0.62f), I, Vec3(0.34f, 0.34f, 0.32f), rgbaf(0.18f, 0.35f, 0.55f), 0});   // motor
        for (int k = 0; k < 6; ++k)   // cooling fins
            f.cubes.push_back({Vec3(sheaveX_ + 0.4f, sheaveY_ + 0.36f, sheaveZ_ + 0.36f + 0.1f * k), I, Vec3(0.30f, 0.02f, 0.01f), rgbaf(0.15f, 0.30f, 0.48f), 0});
        f.cubes.push_back({Vec3(sheaveX_, sheaveY_, sheaveZ_ + 0.26f), I, Vec3(0.24f, 0.24f, 0.05f), rgbaf(0.45f, 0.45f, 0.47f), 0});       // brake drum
        const bool bOn = brakeOn_ && brakeEnabled_;
        for (float s : {1.0f, -1.0f})   // brake shoes: close on the drum when applied
            f.cubes.push_back({Vec3(sheaveX_ + s * (bOn ? 0.27f : 0.31f), sheaveY_, sheaveZ_ + 0.26f), I, Vec3(0.03f, 0.16f, 0.06f), bOn ? red : rgbaf(0.5f, 0.2f, 0.18f), 0});
        f.cubes.push_back({Vec3(sheaveX_, sheaveY_, sheaveZ_), I, Vec3(0.05f, 0.05f, 0.4f), dark, 0});   // shaft
        // traction sheave: rim segments and spokes that turn with it
        for (int k = 0; k < 16; ++k) {
            const float a = theta_ + 6.2831853f * k / 16.0f, a2 = a + 6.2831853f / 16.0f;
            const Vec3 p0(sheaveX_ + std::cos(a) * sheaveR_, sheaveY_ + std::sin(a) * sheaveR_, sheaveZ_);
            const Vec3 p1(sheaveX_ + std::cos(a2) * sheaveR_, sheaveY_ + std::sin(a2) * sheaveR_, sheaveZ_);
            f.cubes.push_back({(p0 + p1) * 0.5f, Quat::axisAngle(Vec3(0, 0, 1), a + 3.14159265f / 16.0f), Vec3(0.02f, 0.07f, 0.24f), steel, 0});
            if (k % 4 == 0) segment(f, Vec3(sheaveX_, sheaveY_, sheaveZ_), p0, 0.025f, k == 0 ? yellow : steel);
        }
        const float deflY = my + 0.35f, phi = -(u_ / deflR_);
        for (int k = 0; k < 12; ++k) {
            const float a = phi + 6.2831853f * k / 12.0f;
            segment(f, Vec3(deflX_, deflY, sheaveZ_), Vec3(deflX_ + std::cos(a) * deflR_, deflY + std::sin(a) * deflR_, sheaveZ_), 0.02f, k == 0 ? yellow : steel);
        }
        f.cubes.push_back({Vec3(sheaveX_ + 1.6f, my + 0.9f, sheaveZ_ - 0.9f), I, Vec3(0.25f, 0.8f, 0.3f), rgbaf(0.35f, 0.36f, 0.33f), 0});   // controller cabinet
        const bool ok = state_ != State::Fault && state_ != State::EmergencyStop;
        f.cubes.push_back({Vec3(sheaveX_ + 1.34f, my + 1.4f, sheaveZ_ - 0.9f), I, Vec3(0.01f, 0.04f, 0.04f), ok ? rgbaf(0.2f, 1.0f, 0.3f) : rgbaf(1.0f, 0.15f, 0.1f), 1u});
        // governor sheave and its rope down to the pit (it runs with the car)
        const Vec3 gv(carX_ - 0.45f, my + 0.5f, carZ_ - h.z - 0.3f);
        f.cubes.push_back({gv, Quat::axisAngle(Vec3(1, 0, 0), 0.0f), Vec3(0.02f, 0.16f, 0.16f), governorTripped_ ? red : rgbaf(0.7f, 0.55f, 0.1f), 0});
        segment(f, gv + Vec3(0, -0.16f, 0), Vec3(gv.x, pitY_ + 0.3f, gv.z), 0.004f, dark);
    } else {
        f.cubes.push_back({Vec3(sheaveX_ + 0.4f, pitY_ + 0.4f, sheaveZ_), Quat::axisAngle(Vec3(0, 0, 1), 0.6f), Vec3(0.6f, 0.34f, 0.5f), rgbaf(0.18f, 0.35f, 0.55f), 0});
    }
    // the ropes: chains, thin
    for (const ElevatorRope& r : ropes_) {
        const uint32_t rc = r.broken ? rgbaf(0.48f, 0.40f, 0.33f) : rgbaf(0.42f, 0.42f, 0.40f);
        for (size_t k = 0; k + 1 < r.pc.size(); ++k) segment(f, r.pc[k], r.pc[k + 1], 0.006f, rc);
        for (size_t k = 0; k + 1 < r.pw.size(); ++k) segment(f, r.pw[k], r.pw[k + 1], 0.006f, rc);
    }
    // landing call buttons and indicators (corridor side of every landing)
    for (int fl = 0; fl < floors(); ++fl) {
        const float y = landingY_[(size_t)fl];
        if (std::fabs(y - cam.y) > 40.0f) continue;
        const Vec3 bp(doorX_ - 0.03f, y + 1.1f, doorZ1_ + 0.3f);
        f.cubes.push_back({bp, I, Vec3(0.01f, 0.08f, 0.05f), panelC, 0});
        const bool lamp = calls_[(size_t)fl] != 0;
        f.cubes.push_back({bp + Vec3(-0.012f, 0, 0), I, Vec3(0.006f, 0.025f, 0.025f), lamp ? rgbaf(1.0f, 0.65f, 0.15f) : rgbaf(0.6f, 0.6f, 0.62f), lamp ? 1u : 0u});
        f.cubes.push_back({Vec3(doorX_ - 0.03f, y + 2.55f, 0.5f * (doorZ0_ + doorZ1_)), I, Vec3(0.01f, 0.05f, 0.18f), dark, 0});
        const bool here = fl == currentFloor();
        f.cubes.push_back({Vec3(doorX_ - 0.04f, y + 2.55f, 0.5f * (doorZ0_ + doorZ1_)), I, Vec3(0.004f, 0.03f, 0.12f), here && lit ? rgbaf(1.0f, 0.35f, 0.1f) : dark, here && lit ? 1u : 0u});
    }
}

}  // namespace ag
