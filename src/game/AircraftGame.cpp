// Aircraft in the game: loading the .acf types, parking at the airbase, entering and leaving,
// controls (mouse aim, keyboard, gamepad, joystick), the flight model against the voxel world
// and terrain, crashes, guns and bombs, tyre tracks in the sand, lights, audio, cameras and
// the flight HUD.
#include <algorithm>
#include <cmath>
#include <filesystem>

#include "core/Log.h"
#include "game/Game.h"

namespace ag {

using namespace flight;

namespace {
constexpr float kCrashSpeed = 18.0f;    // m/s: hitting a building faster than this destroys the aircraft
constexpr float kCrashSink = 12.0f;     // m/s: vertical impact that destroys the airframe
constexpr float kBulletLife = 3.0f;

float sstep(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}
Realism realismOf(int v) { return v <= 0 ? Realism::Arcade : (v == 1 ? Realism::Realistic : Realism::Simulator); }
float maxThrottle(const AircraftDef& d) {
    for (const Engine& e : d.engines)
        if (e.type == Engine::Type::Piston || e.thrustAB > 0) return 1.1f;   // war emergency power / afterburner
    return 1.0f;
}
}  // namespace

// ------------------------------------------------------------------ setup --

void Game::loadAircraft() {
    acDefs_.clear();
    acParts_.clear();
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("data/aircraft", ec))
        if (e.path().extension() == ".acf") files.push_back(e.path().generic_string());
    std::sort(files.begin(), files.end());
    for (const std::string& f : files) {
        AircraftDef d;
        std::string err;
        if (!d.load(f, err)) { logf("aircraft: %s", err.c_str()); continue; }
        acDefs_.push_back(std::move(d));
    }
    acParts_.resize(acDefs_.size());
    for (size_t i = 0; i < acDefs_.size(); ++i) {
        buildAircraftMeshes(acDefs_[i], meshBank_, acParts_[i], &modelPak_);
        logf("aircraft: %s (%s), %.0f kg empty, %zu surfaces, radius %.1f m", acDefs_[i].name.c_str(), acDefs_[i].file.c_str(),
             acDefs_[i].massEmpty, acDefs_[i].surfaces.size(), acParts_[i].radius);
    }
    if (acDefs_.empty()) logf("aircraft: none found in data/aircraft");
    size_t verts = 0, tris = 0;
    for (const SmoothMesh& m : meshBank_.meshes()) { verts += m.v.size(); tris += m.idx.size() / 3; }
    logf("aircraft: mesh bank now %zu meshes, %zu vertices, %zu triangles", meshBank_.meshes().size(), verts, tris);
}

// Parking at the airbase: the fighters on the apron next to the spawn, the B-52 at the
// runway threshold (it needs the whole runway).
static bool computeB52HangarPose(const world::World& W, const TerrainSystem& T, Vec3& outCenter, float& outYaw) {
    const world::Poi* r0 = W.findPoi("runway_start");
    const world::Poi* r1 = W.findPoi("runway_end");
    if (!r0 || !r1) return false;
    Vec3 rStart(r0->x, r0->y, r0->z);
    Vec3 rEnd(r1->x, r1->y, r1->z);
    Vec3 rDelta = rEnd - rStart;
    float rLen = length(rDelta);
    if (rLen < 200.0f) return false;
    Vec3 rFwd   = rDelta / rLen;
    Vec3 rRight = normalize(cross(rFwd, Vec3(0, 1, 0)));
    // Place Strategic Bomber Hangar 92 m clear off the runway centerline (310 m down from threshold),
    // facing straight toward the runway with a dedicated concrete taxiway apron!
    outCenter = rStart + rFwd * std::min(310.0f, rLen * 0.35f) + rRight * 92.0f;
    outCenter.y = T.height(outCenter.x, outCenter.z);
    Vec3 hFwd = rRight * -1.0f; // doors face the runway
    outYaw = std::atan2(hFwd.x, hFwd.z);
    return true;
}

void Game::placeAircraft(bool all) {
    if (!activeMap_.id.empty() && !activeMap_.allowsAnyAircraft()) { planes_.clear(); return; }
    const world::World& W = sim_->data();
    const world::Poi* sp = W.findPoi("spawn_player");
    const world::Poi* b52 = W.findPoi("b52_parking");
    Vec3 base = sp ? Vec3(sp->x, sp->y, sp->z) : Vec3(-2198.0f, 8.0f, 1945.0f);
    Vec3 b52Pos = b52 ? Vec3(b52->x, b52->y, b52->z) : Vec3(-2280.0f, base.y, 1995.0f);
    float b52Yaw = kPi;
    if (false && computeB52HangarPose(W, sim_->terrain(), b52Pos, b52Yaw)) {
        // Stamp 100% REAL COLLIDABLE, DESTRUCTIBLE 25cm VOXEL Strategic Bomber Hangar directly into VoxelWorld!
        if (all) {
            sim_->voxels().loadAround(b52Pos, 130.0f);
            const auto& pal = W.palette;
            auto pickPal = [&](uint8_t mat, uint8_t tr, uint8_t tg, uint8_t tb) -> uint8_t {
                uint8_t best = 1;
                int bestScore = 1e9;
                for (size_t i = 1; i < pal.size(); ++i) {
                    if (pal[i].material != mat) continue;
                    int dr = (int)pal[i].r - (int)tr;
                    int dg = (int)pal[i].g - (int)tg;
                    int db = (int)pal[i].b - (int)tb;
                    int sc = dr * dr + dg * dg + db * db;
                    if (sc < bestScore) { bestScore = sc; best = (uint8_t)i; }
                }
                if (bestScore < 1e8) return best;
                // Fallback: closest color regardless of material
                for (size_t i = 1; i < pal.size(); ++i) {
                    if (pal[i].material == world::MAT_AIR || pal[i].material == world::MAT_WATER_DECOR ||
                        pal[i].material == world::MAT_GLASS || pal[i].material == world::MAT_FOLIAGE) continue;
                    int dr = (int)pal[i].r - (int)tr;
                    int dg = (int)pal[i].g - (int)tg;
                    int db = (int)pal[i].b - (int)tb;
                    int sc = dr * dr + dg * dg + db * db;
                    if (sc < bestScore) { bestScore = sc; best = (uint8_t)i; }
                }
                return best;
            };
            const uint8_t pConcrete = pickPal(world::MAT_CONCRETE, 115, 118, 115);
            const uint8_t pWall     = pickPal(world::MAT_METAL_SHEET, 78, 86, 94);
            const uint8_t pRoof     = pickPal(world::MAT_METAL_SHEET, 60, 68, 76);
            const uint8_t pSteel    = pickPal(world::MAT_STEEL, 44, 48, 54);
            const uint8_t pDoor     = pickPal(world::MAT_STEEL, 58, 66, 74);
            const uint8_t pYellow   = pickPal(world::MAT_CONCRETE, 230, 185, 25);
            const uint8_t pLight    = pickPal(world::MAT_LIGHT, 255, 235, 190);

            // Hangar local basis (axis-aligned or rotated cleanly via yaw)
            const float cy = std::cos(b52Yaw), sy = std::sin(b52Yaw);
            auto& V = sim_->voxels();
            auto stampBox = [&](float x0, float y0, float z0, float x1, float y1, float z1, uint8_t matPal) {
                const float vs = world::gVoxelSize;
                const float invVs = 1.0f / vs;
                int ix0 = (int)std::floor(x0 * invVs), ix1 = (int)std::ceil(x1 * invVs);
                int iy0 = (int)std::floor(y0 * invVs), iy1 = (int)std::ceil(y1 * invVs);
                int iz0 = (int)std::floor(z0 * invVs), iz1 = (int)std::ceil(z1 * invVs);
                for (int iz = iz0; iz < iz1; ++iz) {
                    float lz = ((float)iz + 0.5f) * vs;
                    for (int ix = ix0; ix < ix1; ++ix) {
                        float lx = ((float)ix + 0.5f) * vs;
                        float wx = b52Pos.x + lx * cy + lz * sy;
                        float wz = b52Pos.z - lx * sy + lz * cy;
                        int vx = (int)std::floor(wx * invVs);
                        int vz = (int)std::floor(wz * invVs);
                        for (int iy = iy0; iy < iy1; ++iy) {
                            int vy = (int)std::floor((b52Pos.y + ((float)iy + 0.5f) * vs) * invVs);
                            V.set(vx, vy, vz, matPal);
                        }
                    }
                }
            };

            // 1. Reinforced Concrete Floor Slab inside hangar + Taxiway Apron connecting straight to runway
            stampBox(-36.5f, -0.50f, -31.5f,  36.5f, 0.25f,  31.5f, pConcrete);
            stampBox(-26.0f, -0.50f,  31.5f,  26.0f, 0.25f,  72.0f, pConcrete);
            // Yellow taxiway centerline stripe leading straight out of hangar toward runway
            stampBox(-0.40f,  0.00f, -24.0f,   0.40f, 0.25f,  68.0f, pYellow);

            // 2. Heavy Destructible Corrugated Metal Sidewalls (x = +-35 m, height 18 m, depth 60 m)
            stampBox(-35.50f, 0.25f, -30.5f, -34.50f, 18.0f,  30.5f, pWall);
            stampBox( 34.50f, 0.25f, -30.5f,  35.50f, 18.0f,  30.5f, pWall);
            // 3. Rear Reinforced Blast Wall (z = -30 m)
            stampBox(-35.50f, 0.25f, -30.75f, 35.50f, 19.0f, -29.50f, pWall);

            // 4. External Structural Steel I-Beam Buttresses + Overhead Roof Trusses (every 10 m)
            for (int i = -3; i <= 3; ++i) {
                float bz = (float)i * 9.5f;
                stampBox(-36.50f, 0.25f, bz - 0.50f, -35.50f, 18.5f, bz + 0.50f, pSteel);
                stampBox( 35.50f, 0.25f, bz - 0.50f,  36.50f, 18.5f, bz + 0.50f, pSteel);
                // Interior steel ceiling truss spanning full 70 m width
                stampBox(-34.50f, 17.75f, bz - 0.40f, 34.50f, 18.75f, bz + 0.40f, pSteel);
            }

            // 5. Stepped Pitched Industrial Steel Roof (18.5 m at eaves -> 21.5 m central ridge)
            stampBox(-36.0f, 18.50f, -31.0f, -15.0f, 19.25f, 31.0f, pRoof);
            stampBox( 15.0f, 18.50f, -31.0f,  36.0f, 19.25f, 31.0f, pRoof);
            stampBox(-16.0f, 19.25f, -31.0f,  16.0f, 20.25f, 31.0f, pRoof);
            stampBox( -7.0f, 20.25f, -31.0f,   7.0f, 21.25f, 31.0f, pSteel);

            // 6. Front Fascia Header Beam (leaves 17.25 m clear height for B-52H tail!) + Yellow/Black Hazard Stripes
            stampBox(-35.50f, 17.25f, 29.50f, 35.50f, 19.25f, 30.75f, pWall);
            for (int k = -10; k <= 10; ++k) {
                float sx = (float)k * 3.0f;
                stampBox(sx - 1.25f, 17.25f, 30.75f, sx + 1.25f, 17.75f, 31.00f, (k & 1) ? pYellow : pSteel);
            }

            // 7. Massive Open Sliding Blast Doors parked on left & right front wings
            stampBox(-34.50f, 0.25f, 29.75f, -29.00f, 17.25f, 30.75f, pDoor);
            stampBox( 29.00f, 0.25f, 29.75f,  34.50f, 17.25f, 30.75f, pDoor);

            // 8. Side Maintenance Annex Building (100% destructible voxels)
            stampBox(35.50f, 0.25f, -20.0f, 43.50f, 0.50f,   8.0f, pConcrete);
            stampBox(35.50f, 0.50f, -20.0f, 43.50f, 7.00f, -19.25f, pWall);
            stampBox(35.50f, 0.50f,   7.25f, 43.50f, 7.00f,   8.0f, pWall);
            stampBox(42.75f, 0.50f, -20.0f, 43.50f, 7.00f,   8.0f, pWall);
            stampBox(35.50f, 7.00f, -20.25f, 43.75f, 7.50f,  8.25f, pRoof);

            // 9. Interior Ceiling Voxel Light Panels
            for (float lx : {-16.0f, 16.0f}) {
                for (float lz : {-14.0f, 12.0f}) {
                    stampBox(lx - 1.0f, 18.0f, lz - 0.5f, lx + 1.0f, 18.5f, lz + 0.5f, pLight);
                }
            }
        }
        b52Pos.y += 0.30f; // rest cleanly on the destructible 25cm concrete voxel floor slab
    }
    if (all) {
        planes_.clear();
        for (auto& ap : acParts_) ap.voxelBlueprintBuilt = false;
    }
    int fighter = 0;
    for (size_t t = 0; t < acDefs_.size(); ++t) {
        const AircraftDef& d = acDefs_[t];
        Vec3 park;
        float yaw;
        if (d.massEmpty > 40000.0f) {
            park = b52Pos;
            yaw  = b52Yaw; // centered inside Strategic Bomber Hangar facing out toward runway!
        } else {
            park = base + Vec3(-24.0f, 0, -33.0f - 32.0f * fighter++);
            yaw = -kPi * 0.5f;   // facing west (-x), towards the runway
        }
        park.y = sim_->terrain().height(park.x, park.z);
        bool solid = false;
        float g = groundBelow(park.x, park.z, park.y + 6.0f, solid);
        if (!solid) park.y = std::max(park.y, g);
        if (all) {
            Plane p;
            p.type = (int)t;
            p.parkPos = park;
            p.parkYaw = yaw;
            planes_.push_back(std::move(p));
        }
    }
    for (size_t i = 0; i < planes_.size(); ++i) {
        Plane& p = planes_[i];
        if (!all && !(p.wreck && p.wreckTimer < 0)) continue;   // only the ones marked for respawn
        const AircraftDef& d = acDefs_[p.type];
        p.fm.init(&d, p.parkPos, p.parkYaw, true, 0);
        p.fm.engineRunning = false;
        p.pilot.reset();
        p.in = PilotInput();
        p.wreck = false; p.propBroken = false;
        p.wreckTimer = 0;
        p.wreckBodyId = 0;
        p.hasScorch = false;
        p.camSmoothInit = false;
        p.occupied = false;
        p.throttle = 0;
        p.gearDown = true;
        p.flapStep = 0;
        p.airbrake = false;
        p.trim = 0;
        p.engineOn = false;
        p.ammo.clear();
        for (const Gun& g : d.guns) p.ammo.push_back(g.ammo);
        p.gunPhase.assign(d.guns.size(), 0.0f);
        p.bombsLeft = 0;
        for (const BombBay& b : d.bombs) p.bombsLeft += b.count;
        p.trackLast.assign(d.gear.size(), Vec3());
        p.trackValid.assign(d.gear.size(), false);
        p.probePrev.clear();
        p.idleTime = 0;
    }
}

Vec3 Game::focusPoint() const {
    if (trailerCamOn_) return trailerCamPos_;
    if (photoMode_) return freeCamPos_;
    if (myPlane_ >= 0 && myPlane_ < (int)planes_.size()) return planes_[myPlane_].fm.pos;
    if (const Vehicle* v = vehicles_.activeVehicle()) return v->pos + Vec3(0, 2.0f, 0);
    return player_.eye();
}

float Game::flightFovDeg() const { return tpodOn_ ? tpodFov_ : (float)settings_.video.fov; }

// Ground under (x, z) for the wheels and hard points: voxel tops (runway, apron, roofs, debris
// piles) found by a short ray down from just above the aircraft, else the terrain, else water.
GroundHit Game::aircraftGround(float x, float z, float refY) const {
    GroundHit h;
    h.hit = true;
    const TerrainSystem& T = sim_->terrain();
    float ground = T.height(x, z);
    float sea = sim_->data().terrain.seaLevel;
    uint8_t surf = sim_->data().terrain.surfaceAt(x, z);
    switch (surf) {
    case world::SURF_RUNWAY: case world::SURF_ASPHALT: case world::SURF_PLAZA: case world::SURF_SIDEWALK:
        h.friction = 0.85f; h.rolling = 0.015f; break;
    case world::SURF_SAND: h.friction = 0.45f; h.rolling = 0.12f; break;
    case world::SURF_ROCK: h.friction = 0.7f; h.rolling = 0.03f; break;
    case world::SURF_DIRT: case world::SURF_SCRUB: h.friction = 0.55f; h.rolling = 0.06f; break;
    default: h.friction = 0.55f; h.rolling = 0.05f; break;
    }
    const VoxelWorld& V = sim_->voxels();
    float top = refY;
    if (top - ground < 60.0f && !V.get((int)std::floor(x / VS), (int)std::floor(top / VS), (int)std::floor(z / VS))) {
        VoxelHit vh = V.raycast(Vec3(x, top, z), Vec3(0, -1, 0), std::min(40.0f, top - ground + 0.5f));
        if (vh.hit) {
            float y = (vh.y + 1) * VS;
            if (y > ground) { ground = y; h.friction = 0.8f; h.rolling = 0.015f; }
        }
    }
    if (ground < sea) {
        h.y = sea;
        h.water = true;
        h.friction = 0.25f;
        h.rolling = 0.3f;
    } else {
        h.y = ground;
    }
    return h;
}

// ------------------------------------------------------------ enter / exit --

bool Game::enterPlane(int index) {
    if (index < 0 || index >= (int)planes_.size() || myPlane_ >= 0) return false;
    Plane& p = planes_[index];
    if (p.wreck || p.occupied) return false;
    p.occupied = true;
    myPlane_ = index;
    const AircraftDef& d = acDefs_[p.type];
    Vec3 f = p.fm.forward();
    aimYaw_ = std::atan2(f.x, f.z);
    aimPitch_ = 0.05f;
    aimDir_ = normalize(Vec3(std::sin(aimYaw_) * std::cos(aimPitch_), std::sin(aimPitch_), std::cos(aimYaw_) * std::cos(aimPitch_)));
    headYaw_ = headPitch_ = 0;
    chasePos_ = p.fm.pos - f * acParts_[p.type].radius * 2.5f + Vec3(0, 3, 0);
    chaseUp_ = Vec3(0, 1, 0);
    p.gearDown = p.fm.gear > 0.5f;
    p.pilot.reset();
    gStress_ = redStress_ = 0;
    kbPitch_ = kbRoll_ = kbYaw_ = 0;
    pin_ = PlayerInput();
    if (settings_.gameplay.flightRealism == 0) p.engineOn = true;   // arcade: the engine starts by itself
    if (in_) in_->releaseAll();
    if (!d.engines.empty() && d.engines[0].type != Engine::Type::Piston) {
        int aimC = 0, gbuC = 0;
        for (int k = 0; k < 4; ++k) {
            av_.pylonSlot[k] = p.pylonSlot[k];
            av_.pylonLive[k] = p.pylonLive[k];
            if (p.pylonLive[k] == 1) ++aimC;
            else if (p.pylonLive[k] == 2) ++gbuC;
        }
        av_.aim9Left = aimC;
        p.bombsLeft = gbuC;
        if (aimC == 0 && gbuC > 0) av_.secWeapon = 1;
        else if (gbuC == 0 && aimC > 0) av_.secWeapon = 0;
    }
    logf("aircraft: entered %s", d.name.c_str());
    tutSig_.planeEntered++;
    return true;
}

bool Game::exitPlane() {
    if (myPlane_ < 0) return false;
    Plane& p = planes_[myPlane_];
    const AircraftDef& d = acDefs_[p.type];
    bool ditched = p.fm.pos.y < sim_->data().terrain.seaLevel + 2.0f && sim_->terrain().height(p.fm.pos.x, p.fm.pos.z) < sim_->data().terrain.seaLevel;
    if (!(p.fm.onGround() || ditched) || p.fm.tas() > 4.0f) {
        hint("Stop on the ground first (" + keyOf(ACT_WHEEL_BRAKE) + " for wheel brakes).", 3.0f);
        return false;
    }
    // climb out on the left side of the cockpit
    Vec3 left = p.fm.rot.rotate(Vec3(1, 0, 0));
    float half = 0.6f;
    for (const auto& s : d.fuselage) half = std::max(half, s.w);
    Vec3 want = p.fm.worldPoint(d.eye) + normalize(Vec3(left.x, 0, left.z)) * (half + 1.4f);
    Vec3 out = want;
    bool solid = false;
    if (ditched) out.y = sim_->data().terrain.seaLevel;
    else {
        out.y = groundBelow(want.x, want.z, p.fm.pos.y + 2.0f, solid);
        Vec3 safe;
        if (findSafeSpot(Vec3(want.x, out.y, want.z), safe)) out = safe;
    }
    player_.teleport(out + Vec3(0, 0.05f, 0));
    Vec3 f = p.fm.forward();
    float yaw = std::atan2(-f.x, -f.z);
    player_.look(yaw - player_.yaw(), -player_.pitch());
    p.occupied = false;
    p.in = PilotInput();
    myPlane_ = -1;
    pin_ = PlayerInput();
    tutSig_.planeExited++;
    if (in_) in_->releaseAll();
    hint("Out of the " + d.name + ".", 2.5f);
    return true;
}

// ---------------------------------------------------------------- controls --

void Game::updateFlightInput(float dt, Input& in) {
    Plane& p = planes_[myPlane_];
    const AircraftDef& d = acDefs_[p.type];
    const auto& b = settings_.controls.bind;
    auto down = [&](int a) { int k = b[a]; return k > 0 && k < Input::kKeys && in.down[k]; };
    auto pressed = [&](int a) { int k = b[a]; return k > 0 && k < Input::kKeys && in.pressed[k]; };
    Realism realism = realismOf(settings_.gameplay.flightRealism);
    enum : uint16_t { DU = 0x1, DD = 0x2, DL = 0x4, DR = 0x8, BACK = 0x20, LB = 0x100, RB = 0x200, BA = 0x1000, BB = 0x2000, BX = 0x4000, BY = 0x8000 };

    if (pressed(ACT_ENTER_EXIT)) { tpodOn_ = false; laserLocked_ = false; exitPlane(); return; }
    if (pressed(ACT_CONTROL_MODE)) {
        settings_.gameplay.flightControl = settings_.gameplay.flightControl ? 0 : 1;
        hint(settings_.gameplay.flightControl
                 ? "Manual: " + keyOf(ACT_PITCH_UP) + " / " + keyOf(ACT_PITCH_DOWN) + " pitch, " + keyOf(ACT_ROLL_LEFT) + " / " + keyOf(ACT_ROLL_RIGHT) +
                       " roll, " + keyOf(ACT_YAW_LEFT) + " / " + keyOf(ACT_YAW_RIGHT) + " rudder (or stick / gamepad)."
                 : std::string("Mouse aim: point where you want to fly."), 3.0f);
        Vec3 f = p.fm.forward();
        aimYaw_ = std::atan2(f.x, f.z);
        aimPitch_ = std::asin(std::clamp(f.y, -1.0f, 1.0f));
    }
    if (pressed(ACT_AIR_CAMERA) || (in.pad.pressed & BACK)) { tpodOn_ = false; airCam_ = airCam_ ? 0 : 1; headYaw_ = headPitch_ = 0; }
    // Key 8: War Thunder-style Laser Targeting Pod (TGP) camera
    if (in.pressed['8']) {
        tpodOn_ = !tpodOn_;
        if (av_.loadoutOpen) {
        // War Thunder Front-Center Hangar Camera: framed cleanly above the bottom-docked weapons matrix!
        Vec3 pf = p.fm.forward(), pu = p.fm.up();
        Vec3 targetPos = p.fm.pos + pf * 14.5f + pu * 1.15f;
        float kCam = 1.0f - std::exp(-dt * 9.0f);
        camPos_ = (length(camPos_ - targetPos) > 40.0f) ? targetPos : lerp(camPos_, targetPos, kCam);
        // Look slightly below the nose so the jet sits cleanly in the upper 60% above the bottom loadout panel
        Vec3 lookAt = p.fm.pos - pu * 1.35f;
        camFwd_ = normalize(lookAt - camPos_);
        Vec3 rr = normalize(cross(camFwd_, Vec3(0, 1, 0)));
        camUp_ = normalize(cross(rr, camFwd_));
    } else if (tpodOn_) {
            Vec3 f = p.fm.forward();
            tpodYaw_   = std::atan2(f.x, f.z);
            tpodPitch_ = -0.42f;
            tpodFov_   = 28.0f;
            hint("Targeting Pod ON — LMB/T: Laser Lock | Wheel: Zoom | Space: Drop GBU | 8: Exit", 3.5f);
        } else {
            hint("Targeting Pod OFF", 1.5f);
        }
    }
    // Key R: manual 6-sec Arcade gun reload
    bool isJetIn = !d.engines.empty() && d.engines[0].type != Engine::Type::Piston;
    // Hangar / Airport War Thunder Loadout Customizer (Key L when parked on ground)
    if (isJetIn && p.fm.onGround() && p.fm.tas() < 14.0f) {
        if (in.pressed['L']) {
            av_.loadoutOpen = !av_.loadoutOpen;
            audio_->play2D(SND_UI_CLICK, 0.7f, av_.loadoutOpen ? 1.15f : 0.9f);
        }
        if (av_.loadoutOpen) {
            if (in.pressed['1']) { av_.loadoutPreset=0; av_.pylonSlot[0]=1; av_.pylonSlot[1]=1; av_.pylonSlot[2]=1; av_.pylonSlot[3]=1; applyLoadout(p); }
            if (in.pressed['2']) { av_.loadoutPreset=1; av_.pylonSlot[0]=1; av_.pylonSlot[1]=2; av_.pylonSlot[2]=2; av_.pylonSlot[3]=1; applyLoadout(p); }
            if (in.pressed['3']) { av_.loadoutPreset=2; av_.pylonSlot[0]=2; av_.pylonSlot[1]=2; av_.pylonSlot[2]=2; av_.pylonSlot[3]=2; applyLoadout(p); }
            if (in.pressed['4']) { av_.loadoutPreset=3; av_.pylonSlot[0]=0; av_.pylonSlot[1]=0; av_.pylonSlot[2]=0; av_.pylonSlot[3]=0; applyLoadout(p); }
        }
    } else if (av_.loadoutOpen) {
        av_.loadoutOpen = false;
    }

    // War Thunder Exact Jet Secondary Weapons & Countermeasures:
    // - [U] or [Tab]: Switch Secondary Weapon (AIM-9M <-> GBU-12)
    // - [Space]: On AIM-9M: 1st press spools IR Seeker -> press again (especially when locked) to launch!
    //            On GBU-12: drops GBU-12 bomb.
    // - [E]: Countermeasure Flares / Chaff! (V=Camera, X=Flaps, H=Airbrake remain 100% intact!)
    bool jetBombPulse = false;
    if (isJetIn && !p.wreck && !av_.loadoutOpen) {
        if (in.pressed['U'] || in.pressed[0x09]) { // U or Tab
            if (av_.secWeapon == 0 && p.bombsLeft > 0) {
                av_.secWeapon = 1;
                av_.seekerOn = false;
                audio_->play2D(SND_UI_CLICK, 0.6f, 0.95f);
            } else if (av_.secWeapon == 1 && av_.aim9Left > 0) {
                av_.secWeapon = 0;
                audio_->play2D(SND_UI_CLICK, 0.6f, 1.15f);
            } else if (av_.aim9Left > 0) {
                av_.secWeapon = 0;
            } else if (p.bombsLeft > 0) {
                av_.secWeapon = 1;
                av_.seekerOn = false;
            }
        }
        // Auto-fallback if active secondary weapon is depleted
        if (av_.secWeapon == 0 && av_.aim9Left <= 0 && p.bombsLeft > 0) { av_.secWeapon = 1; av_.seekerOn = false; }
        if (av_.secWeapon == 1 && p.bombsLeft <= 0 && av_.aim9Left > 0) { av_.secWeapon = 0; }

        if (pressed(ACT_DROP_BOMB) || (in.pad.pressed & BB)) {
            if (av_.secWeapon == 0 && av_.aim9Left > 0) {
                if (!av_.seekerOn) {
                    av_.seekerOn = true;
                    audio_->play2D(SND_UI_CLICK, 0.65f, 1.3f);
                } else if (av_.aim9Cd <= 0.0f) {
                    launchAim9(p, myPlane_);
                }
            } else if (p.bombsLeft > 0) {
                jetBombPulse = true;
            }
        }
        if (in.pressed['E'] && av_.flareCd <= 0.0f && av_.flaresLeft > 0) {
            launchFlares(p);
        }
    }

    if (in.pressed['R'] && realism == Realism::Arcade && p.gunReloadTimer <= 0.0f && !d.guns.empty()) {
        int curA = 0, maxA = 0;
        for (size_t g = 0; g < d.guns.size() && g < p.ammo.size(); ++g) { curA += p.ammo[g]; maxA += d.guns[g].ammo; }
        if (curA < maxA) {
            p.gunReloadTimer = 6.0f;
            hint("Reloading guns (6s)...", 2.0f);
        }
    }
    if (pressed(ACT_FLIGHT_DEBUG)) flightDebug_ = !flightDebug_;
    if (pressed(ACT_GEAR) || (in.pad.pressed & BY) || (in.joy.pressed & 4u)) {
        if (p.gearDown && p.fm.onGround()) hint("Weight on wheels: the gear will not retract.", 2.0f);
        else p.gearDown = !p.gearDown;
    }
    if (pressed(ACT_FLAPS) || (in.pad.pressed & BX) || (in.joy.pressed & 8u)) {
        p.flapStep = (p.flapStep + 1) % 3;
        static const char* fn[] = {"Flaps up", "Flaps takeoff", "Flaps landing"};
        hint(fn[p.flapStep], 1.5f);
    }
    if (pressed(ACT_AIRBRAKE) || (in.pad.pressed & LB) || (in.joy.pressed & 16u)) p.airbrake = !p.airbrake;
    if (pressed(ACT_ENGINE)) {
        p.engineOn = !p.engineOn;
        hint(p.engineOn ? "Engine start." : "Engine off.", 1.5f);
    }
    float tUp = down(ACT_TRIM_UP) || (in.pad.buttons & DD) ? 1.0f : 0.0f, tDn = down(ACT_TRIM_DOWN) || (in.pad.buttons & DU) ? 1.0f : 0.0f;
    p.trim = std::clamp(p.trim + (tUp - tDn) * dt * 0.25f, -1.0f, 1.0f);
    // throttle: mouse wheel (War Thunder style), keys / triggers, or joystick throttle axis
    float tmax = maxThrottle(d);
    float thrRate = (down(ACT_THROTTLE_UP) ? 0.75f : 0.0f) - (down(ACT_THROTTLE_DOWN) ? 0.75f : 0.0f) + (in.pad.rt - in.pad.lt) * 0.65f;
    float before = p.throttle;
    if (tpodOn_) {
        if (in.wheel != 0) tpodFov_ = std::clamp(tpodFov_ - (float)in.wheel * 3.5f, 6.0f, 48.0f);
        p.throttle = std::clamp(p.throttle + thrRate * dt, 0.0f, tmax);
    } else {
        p.throttle = std::clamp(p.throttle + thrRate * dt + (float)in.wheel * 0.10f, 0.0f, tmax);
    }
    if (before < 1.0f && p.throttle > 1.0f && thrRate > 0 && before > 0.99f - thrRate * dt) {}
    static float lastJoyThr = -2;
    if (in.joy.connected && in.joy.throttle >= 0) {
        if (std::fabs(in.joy.throttle - lastJoyThr) > 0.01f) {
            lastJoyThr = in.joy.throttle;
            p.throttle = in.joy.throttle * tmax;   // the last 9 % of the lever is WEP / afterburner
        }
    }
    // stick
    bool mouseAim = settings_.gameplay.flightControl == 0;
    bool freelook = down(ACT_FREELOOK);
    float sens = 0.0022f * settings_.controls.sensitivity / 50.0f * (float)settings_.video.fov / 70.0f;
    float ySign = settings_.controls.invertY ? 1.0f : -1.0f;
    if (tpodOn_) {
        float tSens = sens * (tpodFov_ / 38.0f);
        tpodYaw_   -= in.mouseDX * tSens;
        tpodPitch_  = std::clamp(tpodPitch_ + ySign * in.mouseDY * tSens, -1.52f, 0.15f);
        if ((pressed(ACT_FIRE) && !ui_.mouseOverUi()) || in.pressed['T']) {
            Vec3 podPos = p.fm.worldPoint(Vec3(0.0f, -0.78f, 2.1f));
            Vec3 podDir = normalize(Vec3(std::sin(tpodYaw_) * std::cos(tpodPitch_), std::sin(tpodPitch_), std::cos(tpodYaw_) * std::cos(tpodPitch_)));
            AimHit th = aim(podPos, podDir, 8000.0f, myPlane_);
            if (th.hit) {
                laserTarget_ = th.point;
                laserLocked_ = true;
                audio_->play(SND_C4_PLACE, podPos, 0.4f, 1.8f);
                hint("LASER LOCKED — Press Space/B to release GBU!", 2.5f);
            } else if (podDir.y < -0.02f) {
                float t = (sim_->terrain().height(podPos.x, podPos.z) - podPos.y) / podDir.y;
                if (t > 10.0f && t < 8000.0f) {
                    Vec3 pt = podPos + podDir * t;
                    pt.y = sim_->terrain().height(pt.x, pt.z);
                    laserTarget_ = pt;
                    laserLocked_ = true;
                    audio_->play(SND_C4_PLACE, podPos, 0.4f, 1.8f);
                    hint("LASER LOCKED (Ground) — Press Space/B to release GBU!", 2.5f);
                }
            }
        }
    } else if (mouseAim && !freelook) {
        if (realism == Realism::Arcade) {
            if (!p.mouseRig.initialized) p.mouseRig.reset(p.fm.forward());
            p.mouseRig.rotateAim(in.mouseDX * sens, ySign * in.mouseDY * sens);
            aimDir_ = p.mouseRig.aimDir;
            aimYaw_ = std::atan2(aimDir_.x, aimDir_.z);
            aimPitch_ = std::asin(std::clamp(aimDir_.y, -0.99f, 0.99f));
        } else {
            aimYaw_ -= in.mouseDX * sens;
            aimPitch_ = std::clamp(aimPitch_ + ySign * in.mouseDY * sens, -1.38f, 1.38f);
            aimDir_ = normalize(Vec3(std::sin(aimYaw_) * std::cos(aimPitch_), std::sin(aimPitch_), std::cos(aimYaw_) * std::cos(aimPitch_)));
        }
    }
    if (freelook) {
        headYaw_ = std::clamp(headYaw_ - in.mouseDX * sens, -2.6f, 2.6f);
        headPitch_ = std::clamp(headPitch_ + ySign * in.mouseDY * sens, -1.2f, 1.4f);
    } else {
        float k = std::exp(-dt * 6.0f);
        headYaw_ *= k;
        headPitch_ *= k;
    }
    auto axis = [&](float& v, float target) {
        float rate = (std::fabs(target) > std::fabs(v) && target * v >= 0) ? 3.5f : 7.0f;
        v += std::clamp(target - v, -rate * dt, rate * dt);
    };
    float inv = settings_.gameplay.invertPitch ? -1.0f : 1.0f;
    axis(kbPitch_, ((down(ACT_PITCH_UP) ? 1.0f : 0.0f) - (down(ACT_PITCH_DOWN) ? 1.0f : 0.0f)) * inv);
    axis(kbRoll_, (down(ACT_ROLL_RIGHT) ? 1.0f : 0.0f) - (down(ACT_ROLL_LEFT) ? 1.0f : 0.0f));
    bool yawR = down(ACT_YAW_RIGHT) && !(isJetIn && in.down['E']);
    axis(kbYaw_, (yawR ? 1.0f : 0.0f) - (down(ACT_YAW_LEFT) ? 1.0f : 0.0f));
    float pitch = kbPitch_ + (-in.pad.ly + in.joy.y) * inv;
    float roll = kbRoll_ + in.pad.lx + in.joy.x;
    float yaw = kbYaw_ + in.pad.rx + in.joy.rudder;
    // G-LOC: an unconscious pilot does nothing
    float conscious = 1.0f - sstep(0.95f, 1.05f, gStress_);
    PilotInput& pi = p.in;
    pi.mouseAim = mouseAim && conscious > 0.5f;
    pi.aimDir = aimDir_;
    pi.pitch = std::clamp(pitch, -1.0f, 1.0f) * conscious;
    pi.roll = std::clamp(roll, -1.0f, 1.0f) * conscious;
    pi.yaw = std::clamp(yaw, -1.0f, 1.0f) * conscious;
    pi.throttle = p.throttle;
    pi.flaps = p.flapStep * 0.5f;
    pi.airbrake = p.airbrake ? 1.0f : 0.0f;
    pi.brake = (down(ACT_WHEEL_BRAKE) || (in.pad.buttons & RB) || (in.joy.buttons & 32u)) ? 1.0f : 0.0f;
    if (realism == Realism::Arcade && p.throttle < 0.02f && p.fm.onGround()) pi.brake = 1.0f;   // arcade: idle = brakes
    pi.trim = p.trim;
    pi.gearDown = p.gearDown;
    pi.engineOn = p.engineOn;
    flightFire_ = !tpodOn_ && ((down(ACT_FIRE) && !ui_.mouseOverUi()) || (in.pad.buttons & BA) || (in.joy.buttons & 1u));
    flightBomb_ = isJetIn ? (jetBombPulse || (av_.secWeapon == 1 && (down(ACT_ALT_FIRE) || (in.joy.buttons & 2u)))) : (down(ACT_DROP_BOMB) || down(ACT_ALT_FIRE) || (in.pad.buttons & BB) || (in.joy.buttons & 2u));
    (void)DL; (void)DR;
    // headless tests drive the plane directly
    if (testFlightOn_) {
        pi.mouseAim = false;
        pi.pitch = testFlight_.pitch;
        pi.roll = testFlight_.roll;
        pi.yaw = testFlight_.yaw;
        p.throttle = pi.throttle = testFlight_.throttle;
        pi.brake = testFlight_.brake ? 1.0f : 0.0f;
        if (testFlight_.flaps >= 0) { p.flapStep = testFlight_.flaps; pi.flaps = p.flapStep * 0.5f; }
        if (testFlight_.gear >= 0) { p.gearDown = testFlight_.gear != 0; pi.gearDown = p.gearDown; }
        p.engineOn = pi.engineOn = true;
        flightFire_ = testFlight_.fire;
        flightBomb_ = testFlight_.bomb;
    }
    // G tolerance: blackout above ~5-6 G sustained (higher with a G suit in the jets), redout below -2.5 G
    bool gfx = settings_.gameplay.blackout && realism != Realism::Arcade;
    float G = p.fm.gLoad;
    float tol = (realism == Realism::Simulator ? 5.2f : 6.2f) + (d.fbw ? 2.0f : 0.0f);
    if (gfx && G > tol) gStress_ += (G - tol) * 0.22f * dt;
    else gStress_ -= (gStress_ > 1.0f ? 0.12f : 0.3f) * dt;   // waking up from G-LOC takes a while
    if (gfx && G < -2.5f) redStress_ += (-2.5f - G) * 0.35f * dt;
    else redStress_ -= 0.4f * dt;
    gStress_ = std::clamp(gStress_, 0.0f, 1.25f);
    redStress_ = std::clamp(redStress_, 0.0f, 1.0f);
}

// ------------------------------------------------------------- simulation --

void Game::fixedStepAircraft(float dt) {
    for (size_t i = 0; i < planes_.size(); ++i) stepPlane(planes_[i], (int)i, dt);
    updateBullets(dt);
    updateBombs(dt);
    updateMissilesAndFlares(dt);
}

void Game::stepPlane(Plane& p, int index, float dt) {
    const AircraftDef& d = acDefs_[p.type];
    const AircraftParts& parts = acParts_[p.type];
    if (p.wreck) {
        p.wreckTimer += dt;
        // Follow the live physical Jolt VoxelBody wreckage for fire/smoke FX
        if (p.wreckBodyId && sim_) {
            if (const VoxelBody* vb = sim_->destruction().body(p.wreckBodyId)) {
                p.fm.pos = vb->toWorld(vb->mass.com);
            }
        }
        // Replaced at its parking spot after a while (when nobody is watching it closely)
        if (p.wreckTimer > 60.0f && length(p.fm.pos - camPos_) > 80.0f) { p.wreckTimer = -1; placeAircraft(false); }
        return;
    }
    bool moving = p.fm.tas() > 0.05f || !p.fm.onGround() || p.fm.rpm > 1.0f || p.fm.spool > 0.06f;
    if (!p.occupied && !moving && !p.engineOn) {
        // parked and asleep: nothing to integrate. Return to the parking spot if abandoned far away.
        if (length(p.fm.pos - p.parkPos) > 20.0f && length(p.fm.pos - focusPoint()) > 300.0f) {
            p.idleTime += dt;
            if (p.idleTime > 90.0f) { p.wreck = true; p.wreckTimer = -1; placeAircraft(false); }
        }
        return;
    }
    p.idleTime = 0;
    if (!p.occupied) {
        p.in = PilotInput();
        p.in.mouseAim = false;
        p.in.throttle = 0;
        p.in.brake = 1.0f;   // parking brake
        p.in.gearDown = true;
        p.in.engineOn = p.engineOn;
    }
    Realism realism = realismOf(settings_.gameplay.flightRealism);
    float refY = p.fm.pos.y + 4.0f;
    GroundFn ground = [this, refY](float x, float z) { return aircraftGround(x, z, refY); };
    p.in.agl = p.fm.wheelHeight(ground);   // radar altitude: arcade terrain floor and auto-flare
    const bool arcadeAim = p.occupied && !testFlightOn_ && realism == Realism::Arcade && settings_.gameplay.flightControl == 0;
    Controls c;
    if (arcadeAim) {
        if (!p.mouseRig.initialized) p.mouseRig.reset(p.fm.forward());
        float flaps = p.flapStep == 1 ? 0.4f : (p.flapStep == 2 ? 1.0f : 0.0f);
        // War Thunder MouseFlight controller: mouse aims target circle, A/D overrides manual roll, W/S throttle!
        c = p.mouseRig.computeControls(p.fm, dt, kbRoll_, p.throttle, p.in.brake, p.gearDown, flaps, p.engineOn);
        c.airbrake = p.airbrake ? 1.0f : 0.0f;
        // Lift-off helper: gently raise aim to 7 deg climb-out on liftoff
        if (lastOnGround_ && !p.fm.onGround() && p.mouseRig.aimDir.y < 0.12f) {
            p.mouseRig.aimDir.y = 0.14f;
            p.mouseRig.aimDir = normalize(p.mouseRig.aimDir);
            aimDir_ = p.mouseRig.aimDir;
        }
        // Auto-deploy landing gear when low, slow, and descending with throttle pulled back
        if (!p.gearDown && !p.fm.onGround() && p.in.agl < 80.0f && p.fm.vsi() < -1.0f && p.throttle < 0.5f &&
            p.fm.tas() < 1.7f * Pilot::stallSpeed(p.fm)) {
            p.gearDown = true;
            p.flapStep = 2;
            hint("Gear and flaps down: align with the runway and cut throttle to land.", 3.0f);
        }
    } else {
        c = p.pilot.fly(p.fm, p.in, realism, dt);
    }
    lastOnGround_ = p.occupied ? p.fm.onGround() : lastOnGround_;
    if (p.propBroken) {
        c.throttle = 0.0f;
        c.engineOn = false;
        p.throttle = 0.0f;
        p.engineOn = false;
        p.fm.rpm   = 0.0f;
    }
    float before = p.fm.tas();

    // Realistic / Simulator mode -> modular SINK Aero 6-DoF DLL (sink_aero.dll)
    // Arcade mode (default) -> MouseFlight + Newton FlightModel with Arcade lateral stability
    bool steppedByAero = false;
    if (p.occupied && realism != Realism::Arcade) {
        auto& aero = flight::AeroModule::instance();
        if (aero.load()) {
            auto gh = ground(p.fm.pos.x, p.fm.pos.z);
            float gy = gh.hit ? gh.y : sim_->terrain().height(p.fm.pos.x, p.fm.pos.z);
            if (!p.aeroHandle) {
                const char* mdl = flight::AeroModule::profileForAircraft(d.name);
                float yaw = std::atan2(p.fm.forward().x, p.fm.forward().z);
                p.aeroHandle = aero.create("data/aero", mdl, p.fm.pos.x, p.fm.pos.y, p.fm.pos.z, gy, yaw, p.fm.tas());
            }
            if (p.aeroHandle) {
                if (!p.aeroActive) {
                    float phi = std::atan2(-p.fm.right().y, std::max(0.05f, p.fm.up().y));
                    float tht = p.fm.pitchDeg() * kDeg2Rad;
                    float psi = std::atan2(p.fm.forward().x, p.fm.forward().z);
                    aero.sync(p.aeroHandle, p.fm.pos.x, p.fm.pos.y, p.fm.pos.z, gy,
                              p.fm.vel.x, p.fm.vel.y, p.fm.vel.z, phi, tht, psi);
                    p.aeroActive = true;
                }
                SinkAeroState st{};
                if (aero.step(p.aeroHandle, dt, c.roll, -c.pitch, c.yaw,
                              c.throttle, c.flaps, c.gearDown, c.brake, gy, st) && st.valid) {
                    p.fm.pos = Vec3(st.pos[0], st.pos[1], st.pos[2]);
                    p.fm.vel = Vec3(st.vel[0], st.vel[1], st.vel[2]);
                    // Exact SINK orientation (+Z forward, +Y up, -X right):
                    // compass heading psi -> yaw around +Y is -psi; nose-up theta -> -theta around +X; right-bank phi -> +phi around +Z
                    Quat qYaw   = Quat::axisAngle(Vec3(0, 1, 0), -st.euler[2]);
                    Quat qPitch = Quat::axisAngle(Vec3(1, 0, 0), -st.euler[1]);
                    Quat qRoll  = Quat::axisAngle(Vec3(0, 0, 1),  st.euler[0]);
                    p.fm.rot    = normalize(qYaw * qPitch * qRoll);
                    p.fm.omega  = Vec3(-st.omega[1], -st.omega[2], st.omega[0]);
                    p.fm.alpha  = st.alphaRad;
                    p.fm.beta   = st.betaRad;
                    p.fm.gLoad  = st.gLoad;
                    p.fm.gear   = std::clamp(p.fm.gear  + ((c.gearDown ? 1.0f : 0.0f) - p.fm.gear)  * std::min(1.0f, dt * 1.6f), 0.0f, 1.0f);
                    p.fm.flaps  = std::clamp(p.fm.flaps + (c.flaps - p.fm.flaps) * std::min(1.0f, dt * 1.5f), 0.0f, 1.0f);
                    steppedByAero = true;
                }
            }
        }
    } else {
        p.aeroActive = false;
    }

    if (!steppedByAero) {
        if (realism == Realism::Arcade && c.throttle > 0.05f) {
            c.throttle = std::min(1.28f, c.throttle * 1.28f);
        }
        p.fm.step(dt, c, ground);
        // ArcadeJetFlightExample-style lateral side-slip damping in Arcade air:
        // keeps aircraft carving smoothly along its nose without soapy sideways drift!
        if (arcadeAim && !p.fm.onGround() && p.fm.tas() > 25.0f) {
            Vec3 vLocal = p.fm.rot.conj().rotate(p.fm.vel);
            vLocal.x *= std::exp(-3.2f * dt);
            p.fm.vel = p.fm.rot.rotate(vLocal);
        }
    }
    // Real wheel braking on runway: smoothly brings plane all the way down to 0 km/h!
    if (p.fm.onGround() && (c.brake > 0.2f || (c.throttle < 0.05f && p.fm.tas() < 28.0f))) {
        float decel = (c.brake > 0.2f ? 14.0f : 4.5f) * dt;
        float sp = p.fm.tas();
        if (sp <= decel + 0.15f) {
            p.fm.vel = Vec3(0, p.fm.vel.y, 0);
        } else {
            float kSp = (sp - decel) / sp;
            p.fm.vel.x *= kSp;
            p.fm.vel.z *= kSp;
        }
    }

    // Real Newton physics with balanced Sandbox thrust (+28%) & true ground braking down to 0 km/h!

    // Auto-retract landing gear disabled per user request — gear (G) is 100% manual!

    // Arcade infinite gun ammo with 6-second airborne reload (bombs & fuel require airport rearm!)
    if (realism == Realism::Arcade && !p.wreck && !d.guns.empty()) {
        int curAmmo = 0;
        for (size_t g = 0; g < d.guns.size() && g < p.ammo.size(); ++g) curAmmo += p.ammo[g];
        if (p.gunReloadTimer > 0.0f) {
            p.gunReloadTimer = std::max(0.0f, p.gunReloadTimer - dt);
            if (p.gunReloadTimer <= 0.0f) {
                for (size_t g = 0; g < d.guns.size() && g < p.ammo.size(); ++g) p.ammo[g] = d.guns[g].ammo;
                if (p.occupied) hint("Guns reloaded!", 1.8f);
            }
        } else if (curAmmo <= 0) {
            p.gunReloadTimer = 6.0f;
            if (p.occupied) hint("Ammo depleted — reloading guns (6s)...", 2.0f);
        }
    }

    // Airport Rearm, Refuel & Repair (stop on runway for 8 seconds — War Thunder style!)
    if (p.occupied && !p.wreck && p.fm.onGround() && p.fm.tas() < 3.0f) {
        bool atAirport = (length(p.fm.pos - p.parkPos) < 160.0f);
        if (!atAirport && sim_) {
            const auto* r0 = sim_->data().findPoi("runway_start");
            const auto* r1 = sim_->data().findPoi("runway_end");
            if (r0 && r1) {
                Vec3 a(r0->x, 0, r0->z), b(r1->x, 0, r1->z), q(p.fm.pos.x, 0, p.fm.pos.z);
                Vec3 ab = b - a;
                float l2 = std::max(1.0f, dot(ab, ab));
                float t = std::clamp(dot(q - a, ab) / l2, 0.0f, 1.0f);
                if (length(q - (a + ab * t)) < 120.0f) atAirport = true;
            }
        }
        int maxBombs = 0;
        for (const BombBay& bb : d.bombs) maxBombs += bb.count;
        int curA = 0, maxA = 0;
        for (size_t g = 0; g < d.guns.size() && g < p.ammo.size(); ++g) { curA += p.ammo[g]; maxA += d.guns[g].ammo; }
        bool gearDmg = false;
        for (bool gb : p.fm.gearBroken) if (gb) gearDmg = true;
        bool needsService = (p.bombsLeft < maxBombs) || (p.fm.fuel < d.fuelMax * 0.98f) || (curA < maxA) ||
                            p.propBroken || gearDmg ||
                            (p.fm.damageEngine + p.fm.damageWings + p.fm.damageTail > 0.01f);
        if (atAirport && needsService) {
            p.rearmTimer += dt;
            if (p.rearmTimer >= 8.0f) {
                p.bombsLeft = maxBombs;
                p.fm.fuel = d.fuelMax;
                for (size_t g = 0; g < d.guns.size() && g < p.ammo.size(); ++g) p.ammo[g] = d.guns[g].ammo;
                p.gunReloadTimer = 0.0f;
                p.propBroken = false;
                p.fm.damageEngine = p.fm.damageWings = p.fm.damageTail = 0.0f;
                std::fill(p.fm.gearBroken.begin(), p.fm.gearBroken.end(), false);
                p.rearmTimer = 0.0f;
                audio_->play(SND_C4_PLACE, p.fm.pos, 0.7f, 1.2f);
                hint("Rearmed, refueled & repaired — ready for takeoff!", 3.0f);
            }
        } else {
            p.rearmTimer = 0.0f;
        }
    } else {
        p.rearmTimer = 0.0f;
    }

    // Physical Jet Exhaust Smoke, High-Altitude Contrails & High-G Wingtip Vortices
    if (!p.wreck) {
        p.fxTimer += dt;
        if (p.fxTimer >= 0.035f) {
            p.fxTimer = 0.0f;
            float tailZ = 1e9f;
            for (const auto& st : d.fuselage) tailZ = std::min(tailZ, st.z);
            bool heavyJet = (d.engines.size() >= 4);
            for (const Engine& e : d.engines) {
                if (e.type != Engine::Type::Jet) continue;
                bool pod = std::fabs(e.pos.x) > 1.0f;
                Vec3 nozL = pod ? (e.pos + Vec3(0, 0, -2.5f)) : Vec3(e.pos.x, e.pos.y, tailZ - 0.35f);
                Vec3 nozW = p.fm.worldPoint(nozL);
                // 1. High-altitude white condensation trails (Contrails > 650 m)
                if (p.fm.pos.y > 650.0f && p.fm.spool > 0.35f) {
                    particles_.dust(nozW, heavyJet ? 1.85f : 1.15f, rgba(0.96f, 0.98f, 1.0f, 0.62f), 1);
                }
                // 2. B-52H dark TF33 turbojet exhaust smoke at high throttle
                else if (heavyJet && p.fm.spool > 0.40f && p.throttle > 0.55f) {
                    float dens = std::clamp((p.throttle - 0.50f) * 1.8f, 0.25f, 0.85f);
                    particles_.smokePuff(nozW, 1.35f + 0.7f * dens, 0.42f * dens);
                }
                // 3. F-16C subtle takeoff/afterburner exhaust haze
                else if (!heavyJet && p.fm.spool > 0.65f && p.throttle > 0.88f && p.fm.pos.y < 380.0f) {
                    particles_.dust(nozW, 0.65f, rgba(0.75f, 0.78f, 0.82f, 0.22f), 1);
                }
            }
            // 4. High-G / High-AoA Wingtip Vortices (silky white vapor ribbons from both wingtips!)
            const AircraftParts& Pfx = acParts_[p.type];
            if (!p.fm.onGround() && p.fm.tas() > 75.0f && Pfx.navLights.size() >= 2 &&
                (std::fabs(p.fm.gLoad) > 3.0f || std::fabs(p.fm.alpha) > 0.17f)) {
                float vStr = std::clamp((std::max(std::fabs(p.fm.gLoad) - 2.8f, std::fabs(p.fm.alpha) * 18.0f - 2.6f)) * 0.22f, 0.18f, 0.65f);
                for (int w = 0; w < 2; ++w) {
                    Vec3 tipW = p.fm.worldPoint(Pfx.navLights[w]);
                    particles_.dust(tipW, heavyJet ? 0.85f : 0.42f, rgba(0.95f, 0.97f, 1.0f, vStr), 1);
                }
            }
        }
    }
    // War Thunder-style propeller ground strike (Realistic / Simulator ONLY):
    // When a piston plane noses over on braking or hits nose-first, blades bend & engine seizes!
    if (!p.wreck && !p.propBroken && realism != Realism::Arcade && !d.engines.empty() && d.engines[0].type == Engine::Type::Piston) {
        float noseZ = -1e9f;
        for (const auto& st : d.fuselage) noseZ = std::max(noseZ, st.z);
        const Engine& pe = d.engines[0];
        Vec3 hubW = p.fm.worldPoint(Vec3(pe.pos.x, pe.pos.y, noseZ + 0.12f));
        float propR = std::max(1.1f, pe.propDiameter * 0.5f);
        auto ghProp = ground(hubW.x, hubW.z);
        float gyProp = ghProp.hit ? ghProp.y : sim_->terrain().height(hubW.x, hubW.z);
        if (hubW.y - propR * 0.88f <= gyProp + 0.10f && (p.fm.rpm > 120.0f || p.fm.tas() > 4.0f || p.fm.pitchDeg() < -6.0f)) {
            p.propBroken      = true;
            p.fm.rpm          = 0.0f;
            p.fm.damageEngine = 1.0f;
            p.throttle        = 0.0f;
            p.engineOn        = false;
            Vec3 hitP(hubW.x, gyProp + 0.08f, hubW.z);
            particles_.sparks(hitP, Vec3(0, 1, 0), 22, 6.5f);
            particles_.dust(hitP, 1.3f, rgba(0.62f, 0.55f, 0.45f, 1), 8);
            audio_->play(SND_METAL1, hitP, 1.0f, 0.62f);
            if (p.occupied) hint("Propeller struck the ground — blades bent & engine seized!", 4.0f);
        }
    }
    // airframe crash on the ground / water
    float impact = p.fm.lastImpact();
    bool water = p.fm.pos.y < sim_->data().terrain.seaLevel + 1.0f && sim_->terrain().height(p.fm.pos.x, p.fm.pos.z) < sim_->data().terrain.seaLevel;
    if (impact > kCrashSink || (water && before > 45.0f && p.fm.pos.y < sim_->data().terrain.seaLevel + 0.5f)) {
        destroyPlane(p, index, p.fm.pos, water ? "Crashed into the sea" : "Crashed");
        return;
    }
    if (impact > 6.0f && p.occupied) {
        shake(std::min(0.6f, impact / 15.0f));
        audio_->play(SND_IMPACT_HEAVY, p.fm.pos, std::min(1.0f, impact / 10.0f), 0.8f);
    }
    if (p.fm.destroyed) { destroyPlane(p, index, p.fm.pos, "Broke up in flight"); return; }
    planeCollisions(p, index, dt);
    if (p.wreck) return;
    // Supersonic Mach Vapor Cone, Real Sonic Boom & War Thunder Over-Wing High-G Condensation Cloud (jets)
    if (!d.engines.empty() && d.engines[0].type != Engine::Type::Piston && !p.fm.onGround()) {
        float mach = p.fm.mach();
        Vec3 fwd = p.fm.forward();
        Vec3 right = p.fm.right();
        Vec3 up = p.fm.up();
        if (p.occupied) {
            if (!av_.wasSupersonic && mach >= 0.98f && av_.sonicBoomCd <= 0.0f) {
                audio_->play2D(SND_SONIC_BOOM, 1.65f, 1.0f, SndCat::Effects);
                camShakeAir_ = std::max(camShakeAir_, 0.72f);
                av_.sonicBoomCd = 4.5f;
            }
            av_.wasSupersonic = (mach >= 0.94f);
        }
        // Transonic Prandtl-Glauert Vapor Cone (Mach 0.93 .. 1.07) — velocity-matched so it hugs the jet!
        if (mach >= 0.93f && mach <= 1.07f) {
            float coneStr = 1.0f - std::fabs(mach - 1.0f) / 0.07f;
            Vec3 coneCenter = p.fm.pos - fwd * 0.8f;
            particles_.vaporCone(coneCenter, p.fm.vel, fwd, right, up, 3.8f + 1.8f * coneStr, coneStr);
        }
        // War Thunder Over-Wing High-G Condensation Vapor Cloud + Wingtip Vortices
        float aoaDeg = std::fabs(p.fm.alpha / kDeg2Rad);
        float gAbs = std::fabs(p.fm.gLoad);
        if ((gAbs > 3.2f || aoaDeg > 8.5f) && p.fm.tas() > 70.0f) {
            float str = std::clamp(std::max((gAbs - 3.0f) * 0.25f, (aoaDeg - 8.0f) * 0.14f), 0.18f, 1.0f);
            float halfSpan = std::max(4.4f, parts.radius * 0.54f);
            // Dense white volumetric vapor cloud wrapping directly over BOTH wings & LEX strakes!
            particles_.wingCloud(p.fm.pos, p.fm.vel, right, up, fwd, halfSpan, str);
            // Crisp trailing wingtip condensation vortices
            Vec3 tipL = p.fm.worldPoint(Vec3(-halfSpan, 0.05f, -1.4f));
            Vec3 tipR = p.fm.worldPoint(Vec3( halfSpan, 0.05f, -1.4f));
            particles_.wingtipVapor(tipL, p.fm.vel, str);
            particles_.wingtipVapor(tipR, p.fm.vel, str);
        }
    }
    // guns and bombs
    planeGuns(p, index, dt, p.occupied && flightFire_ && p.gunReloadTimer <= 0.0f);
    p.bombTimer = std::max(0.0f, p.bombTimer - dt);
    if (p.occupied && flightBomb_ && p.bombsLeft > 0 && p.bombTimer <= 0) dropBomb(p, index);
    if (!flightBomb_ && p.occupied && p.bombTimer > 0 && d.bombs.size() && d.bombs[0].count <= 6) p.bombTimer = 0;   // fighters: one per press
    // tyre tracks in the sand
    if (sand_) {
        const auto& wc = p.fm.wheelContacts();
        for (size_t w = 0; w < wc.size() && w < p.trackLast.size(); ++w) {
            if (!wc[w].valid || wc[w].load <= 0) { p.trackValid[w] = false; continue; }
            if (!p.trackValid[w]) { p.trackLast[w] = wc[w].p; p.trackValid[w] = true; continue; }
            Vec3 a = p.trackLast[w], bp = wc[w].p;
            if (std::hypot(bp.x - a.x, bp.z - a.z) < 0.3f) continue;
            sand_->tire(a.x, a.z, bp.x, bp.z, wc[w].width, wc[w].load, wc[w].slip, 1.0f);
            p.trackLast[w] = bp;
        }
    }
    (void)parts;
}

// Collision probes (nose, wing tips, tail, fuselage outline) swept against the voxel world.
void Game::planeCollisions(Plane& p, int index, float dt) {
    const AircraftParts& parts = acParts_[p.type];
    const VoxelWorld& V = sim_->voxels();
    std::vector<Vec3> now(parts.probes.size());
    for (size_t i = 0; i < parts.probes.size(); ++i) now[i] = p.fm.worldPoint(parts.probes[i]);
    if (p.probePrev.size() != now.size()) { p.probePrev = now; return; }
    float speed = p.fm.tas();
    for (size_t i = 0; i < now.size(); ++i) {
        Vec3 a = p.probePrev[i], b = now[i];
        Vec3 dv = b - a;
        float len = length(dv);
        VoxelHit vh;
        if (len > 1e-4f) vh = V.raycast(a, dv / len, len + 0.05f);
        else if (V.get((int)std::floor(b.x / VS), (int)std::floor(b.y / VS), (int)std::floor(b.z / VS))) { vh.hit = true; vh.t = 0; }
        if (!vh.hit) continue;
        Vec3 hit = len > 1e-4f ? a + dv / len * vh.t : b;
        Vec3 n((float)vh.nx, (float)vh.ny, (float)vh.nz);
        float vn = length(n) > 0.5f ? -dot(p.fm.vel, n) : speed;
        if (speed > kCrashSpeed && vn > 6.0f) {
            destroyPlane(p, index, hit, "Flew into a building");
            return;
        }
        // slow bump (taxiing into a wall): stop, scrape, a little damage
        if (length(n) > 0.5f && vn > 0) {
            p.fm.vel = p.fm.vel + n * vn * 1.2f;
            p.fm.pos = p.fm.pos + n * 0.1f;
        } else {
            p.fm.vel = p.fm.vel * 0.3f;
        }
        p.fm.damageWings = std::min(1.0f, p.fm.damageWings + vn * 0.01f);
        if (vn > 2.0f) {
            audio_->play(SND_METAL1, hit, std::min(1.0f, vn / 8.0f), 0.8f);
            particles_.sparks(hit, n, 10, 4.0f);
        }
        break;
    }
    for (size_t i = 0; i < now.size(); ++i) now[i] = p.fm.worldPoint(parts.probes[i]);
    p.probePrev = now;
    (void)dt;
}

void Game::destroyPlane(Plane& p, int index, const Vec3& at, const char* cause) {
    if (p.wreck) return;
    const AircraftDef& d = acDefs_[p.type];
    AircraftParts& parts = acParts_[p.type];
    float speed = p.fm.tas();
    Vec3 dir = speed > 1 ? p.fm.vel / speed : Vec3(0, -1, 0);
    p.wreck = true;
    p.wreckTimer = 0;
    p.fm.destroyed = true;
    p.wreckVel = Vec3();
    for (uint32_t* v : {&p.engineVoice, &p.abVoice, &p.airVoice, &p.gunVoice})
        if (*v) { audio_->stopVoice(*v, 0.2f); *v = 0; }
    bool wasMine = p.occupied;

    // Teardown-style real dynamic VoxelBody breakup (replaces old static black wreck!)
    uint32_t bid = 0;
    if (sim_) {
        buildAircraftVoxelBlueprint(parts, meshBank_, sim_->destruction().materials(), parts);
        if (parts.voxelBlueprint.count() > 0) {
            Vec3 originWorld = p.fm.pos + p.fm.rot.rotate(parts.voxelOriginLocal);
            Vec3 bodyVel = p.fm.vel * 0.82f;
            Vec3 bodyAng = p.fm.rot.rotate(p.fm.omega) + rng_.unitSphere() * std::min(1.6f, 0.2f + speed * 0.015f);
            bid = sim_->destruction().spawnBody(parts.voxelBlueprint, originWorld, p.fm.rot, bodyVel, bodyAng, 1);
            p.wreckBodyId = bid;
            if (bid) {
                // Carve impact point right into the spawned airframe so wings/nose snap into tumbling chunks
                float carveR = std::clamp(2.2f + speed * 0.045f, 2.2f, 7.5f);
                p.scorchPos = at;
                p.hasScorch = true;
                sim_->destruction().damageBody(bid, at, carveR, 1.35f + speed * 0.012f);
                sim_->destruction().scorchBody(bid, at, carveR * 1.45f);
                if (speed > 28.0f) {
                    // Secondary structural shear along fuselage axis at high-speed impact
                    sim_->destruction().damageBody(bid, p.fm.pos + dir * (parts.radius * 0.25f), carveR * 0.8f, 1.4f);
                }
            }
        }
    }

    // Impact blast against terrain/buildings + fuel fire
    float fuelK = std::clamp(p.fm.fuel / 2000.0f, 0.0f, 3.0f);
    float r = d.wreckRadius * std::clamp(0.45f + speed / 160.0f, 0.5f, 1.4f);
    float power = 1.2f + 0.5f * fuelK;
    if (speed > 5.0f || wasMine) {
        explodeAt(at, r, power);
        float mass = p.fm.mass();
        if (mass > 20000.0f && speed > 40.0f) {
            explodeAt(at + dir * r * 0.9f, r * 0.8f, power);
            explodeAt(at + dir * r * 1.8f, r * 0.6f, power * 0.8f);
        }
        if (p.bombsLeft > 0) explodeAt(at + Vec3(0, 1, 0), std::min(10.0f, 4.0f + p.bombsLeft * 0.4f), 2.5f);
    }
    shake(wasMine ? 1.0f : std::clamp(60.0f / std::max(10.0f, length(at - camPos_)), 0.0f, 0.8f));
    p.bombsLeft = 0;
    logf("aircraft: %s fractured into VoxelBody #%u (%s) at %.0f km/h, (%.1f %.1f %.1f)",
         d.name.c_str(), bid, cause, speed * 3.6f, at.x, at.y, at.z);
    ++airStats_.crashes;
    if (wasMine) {
        p.occupied = false;
        myPlane_ = -1;
        Vec3 gPos = at;
        gPos.y = std::max(gPos.y, sim_->terrain().height(gPos.x, gPos.z)) + 1.5f;
        player_.teleport(gPos);
        if (settings_.debug.godMode) hint(std::string(cause) + " (god mode).", 3.0f);
        else die(cause);
    }
    (void)index;
}

void Game::damagePlanesNear(const Vec3& c, float radius, float power) {
    for (size_t i = 0; i < planes_.size(); ++i) {
        Plane& p = planes_[i];
        if (p.wreck) continue;
        AircraftParts& parts = acParts_[p.type];
        float reach = radius * 2.0f + parts.radius;
        float dist = length(p.fm.pos - c);
        if (dist > reach) continue;
        float k = (1.0f - dist / reach) * power;
        // Parked plane hit by C4/RPG/explosion: convert immediately into a live physical VoxelBody
        // and carve ONLY the exact blast zone (Teardown-style wing/tail cutting on the tarmac!)
        if (!p.occupied && p.fm.tas() < 2.0f && k > 0.12f && sim_) {
            buildAircraftVoxelBlueprint(parts, meshBank_, sim_->destruction().materials(), parts);
            if (parts.voxelBlueprint.count() > 0) {
                p.wreck = true;
                p.wreckTimer = 0;
                p.fm.destroyed = true;
                for (uint32_t* v : {&p.engineVoice, &p.abVoice, &p.airVoice, &p.gunVoice})
                    if (*v) { audio_->stopVoice(*v, 0.2f); *v = 0; }
                Vec3 originWorld = p.fm.pos + p.fm.rot.rotate(parts.voxelOriginLocal);
                uint32_t bid = sim_->destruction().spawnBody(parts.voxelBlueprint, originWorld, p.fm.rot, Vec3(), Vec3(), 1);
                p.wreckBodyId = bid;
                p.scorchPos = c;
                p.hasScorch = true;
                if (bid) {
                    sim_->destruction().damageBody(bid, c, radius * 1.05f, power * 1.15f);
                    sim_->destruction().scorchBody(bid, c, radius * 1.55f);
                }
                continue;
            }
        }
        p.fm.damageWings = std::min(1.0f, p.fm.damageWings + k * 0.6f);
        p.fm.damageTail = std::min(1.0f, p.fm.damageTail + k * 0.4f);
        p.fm.damageEngine = std::min(1.0f, p.fm.damageEngine + k * 0.5f);
        p.fm.applyImpulse(c, normalize(p.fm.pos - c + Vec3(0, 0.5f, 0)) * k * 3000.0f * radius);
        if (k > 0.55f || p.fm.damageWings + p.fm.damageTail + p.fm.damageEngine > 2.2f) {
            p.fm.destroyed = true;
            if (!p.occupied && p.fm.tas() < 1.0f && !p.engineOn) destroyPlane(p, (int)i, c, "Destroyed");
        }
    }
}

// ----------------------------------------------------------------- weapons --

void Game::planeGuns(Plane& p, int index, float dt, bool firing) {
    const AircraftDef& d = acDefs_[p.type];
    bool any = false;
    for (size_t g = 0; g < d.guns.size(); ++g) {
        if (!firing || p.ammo[g] <= 0) { p.gunPhase[g] = std::min(p.gunPhase[g], 0.99f); continue; }
        const Gun& gun = d.guns[g];
        p.gunPhase[g] += gun.rate * dt;
        while (p.gunPhase[g] >= 1.0f && p.ammo[g] > 0) {
            p.gunPhase[g] -= 1.0f;
            --p.ammo[g];
            any = true;
            Vec3 muzzle = p.fm.worldPoint(gun.pos);
            // harmonised on a point 350 m ahead of the nose
            Vec3 conv = p.fm.worldPoint(Vec3(0, 0, 350.0f));
            Vec3 dir = normalize(conv - muzzle) + rng_.unitSphere() * 0.0018f;
            dir = normalize(dir);
            Bullet b;
            b.p = muzzle;
            b.v = p.fm.vel + dir * gun.speed;
            b.energy = gun.damage * 420.0f;
            b.explosive = gun.damage >= 80.0f;
            b.tracer = (p.ammo[g] % 2) == 0;
            b.plane = index;
            bullets_.push_back(b);
            ++airStats_.shots;
            if (p.ammo[g] % 2 == 0) particles_.muzzle(muzzle, dir);
        }
        // recoil
        if (any) p.fm.applyImpulse(p.fm.worldPoint(gun.pos), p.fm.forward() * (-gun.speed * 0.045f * gun.rate * dt * 0.2f));
    }
    // sound: separate shots for the machine guns, a buzz loop for the rotary cannon
    bool cannon = !d.guns.empty() && d.guns[0].rate > 40;
    if (cannon) {
        if (any && !p.gunVoice) p.gunVoice = audio_->loop(SND_CANNON_LOOP, p.fm.pos, 0.9f, true, SndCat::Effects, 20.0f);
        if (!any && p.gunVoice) { audio_->stopVoice(p.gunVoice, 0.05f); p.gunVoice = 0; }
        if (p.gunVoice) audio_->setVoice(p.gunVoice, p.fm.pos, 0.9f, 1.0f);
    } else if (any) {
        static double lastShot = 0;
        if (time_ - lastShot > 0.065) {
            lastShot = time_;
            audio_->play(SND_MG_SHOT, p.fm.pos, 0.9f, rng_.range(0.92f, 1.06f), SndCat::Effects, 12.0f);
        }
    }
    if (any && p.occupied) camShakeAir_ = std::max(camShakeAir_, cannon ? 0.25f : 0.15f);
}

void Game::dropBomb(Plane& p, int index) {
    const AircraftDef& d = acDefs_[p.type];
    const AircraftParts& P = acParts_[p.type];
    if (d.bombs.empty() || p.bombsLeft <= 0) return;
    const BombBay& bay = d.bombs[0];
    int i = bay.count - p.bombsLeft;
    float x = bay.count <= 6 ? ((float)i - (bay.count - 1) * 0.5f) * bay.spacing : (float)((i % 2) * 2 - 1) * 0.4f;
    float z = bay.count <= 6 ? 0.0f : ((float)(i / 2 % 7) - 3.0f) * bay.spacing;
    bool isJetDrop = !d.engines.empty() && d.engines[0].type != Engine::Type::Piston;
    static const int kGbuIdx[4] = {0, 2, 3, 1}; // Maps UI pylon (L-Out, L-In, R-In, R-Out) -> exact AircraftMesh gbuOffsets!
    int gbuSlot = -1;
    if (isJetDrop && p.occupied) {
        for (int k = 0; k < 4; ++k) if (p.pylonLive[k] == 2) { gbuSlot = k; p.pylonLive[k] = 0; av_.pylonLive[k] = 0; break; }
    }
    Bomb b;
    int gi = (gbuSlot >= 0) ? kGbuIdx[gbuSlot] : -1;
    if (gi >= 0 && P.hasExtractedGbu && P.gbuMeshes[gi] >= 0) {
        b.p = p.fm.worldPoint(P.gbuOffsets[gi] - Vec3(0.0f, 0.12f, 0.0f));
        b.customMesh = P.gbuMeshes[gi];
    } else if (gbuSlot >= 0) {
        static const Vec3 kJetPylonPos[4] = {{-3.45f, -0.34f, -1.05f}, {-1.85f, -0.38f, -0.35f}, {1.85f, -0.38f, -0.35f}, {3.45f, -0.34f, -1.05f}};
        b.p = p.fm.worldPoint(kJetPylonPos[gbuSlot] - Vec3(0.0f, 0.15f, 0.0f));
    } else if (P.hasExtractedGbu && i >= 0 && i < 4 && P.gbuMeshes[i] >= 0) {
        b.p = p.fm.worldPoint(P.gbuOffsets[i] - Vec3(0.0f, 0.12f, 0.0f));
        b.customMesh = P.gbuMeshes[i];
    } else {
        b.p = p.fm.worldPoint(bay.pos + Vec3(x, -0.3f, z));
    }
    b.v = p.fm.vel - p.fm.up() * 1.8f;
    b.plane = index;
    if (p.occupied && laserLocked_) {
        b.guided = true;
        b.targetPos = laserTarget_;
        hint("GBU Released — Tracking Laser Target!", 2.2f);
    }
    b.voice = audio_->play(SND_BOMB_WHISTLE, b.p, 0.5f, 1.0f, SndCat::Effects, 25.0f);
    bombs_.push_back(b);
    ++airStats_.bombs;
    --p.bombsLeft;
    p.fm.payload = std::max(0.0f, p.fm.payload - bay.mass);
    p.bombTimer = bay.count > 6 ? 0.22f : 1e9f;   // bombers ripple, fighters drop one per press
    bool isJetBomb = !d.engines.empty() && d.engines[0].type != Engine::Type::Piston;
    audio_->play(isJetBomb ? SND_GBU_RELEASE : SND_C4_PLACE, b.p, 0.85f, isJetBomb ? 1.0f : 0.5f);
}

void Game::updateBullets(float dt) {
    if (bullets_.empty()) return;
    const float sea = sim_->data().terrain.seaLevel;
    size_t w = 0;
    for (size_t i = 0; i < bullets_.size(); ++i) {
        Bullet b = bullets_[i];
        b.life += dt;
        Vec3 from = b.p;
        b.v.y -= 9.81f * dt;
        b.v = b.v * (1.0f - 0.08f * dt);   // drag
        Vec3 step = b.v * dt;
        float len = length(step);
        bool keep = b.life < kBulletLife && len > 0.01f;
        if (keep) {
            Vec3 dir = step / len;
            AimHit h = aim(from, dir, len, b.plane);
            // the sea
            if (!h.hit && from.y > sea && from.y + step.y <= sea && sim_->terrain().height(from.x, from.z) < sea) {
                float t = (from.y - sea) / std::max(1e-4f, from.y - (from.y + step.y));
                particles_.splash(from + step * t, b.explosive ? 0.7f : 0.4f);
                keep = false;
            }
            // other aircraft
            for (size_t k = 0; k < planes_.size() && keep && !h.hit; ++k) {
                if ((int)k == b.plane) continue;
                Plane& o = planes_[k];
                if (o.wreck) continue;
                Vec3 oc = o.fm.pos - from;
                float t = std::clamp(dot(oc, dir), 0.0f, len);
                float r = acParts_[o.type].radius * 0.45f;
                if (length(from + dir * t - o.fm.pos) < r) {
                    float k2 = b.energy / 4.0e5f;
                    o.fm.damageWings = std::min(1.0f, o.fm.damageWings + k2 * rng_.range(0.0f, 1.0f));
                    o.fm.damageEngine = std::min(1.0f, o.fm.damageEngine + k2 * rng_.range(0.0f, 0.6f));
                    o.fm.damageTail = std::min(1.0f, o.fm.damageTail + k2 * rng_.range(0.0f, 0.5f));
                    particles_.sparks(from + dir * t, dir * -1.0f, 6, 5.0f);
                    if (o.fm.damageWings + o.fm.damageEngine + o.fm.damageTail > 2.2f) o.fm.destroyed = true;
                    if (o.fm.destroyed && !o.occupied && o.fm.tas() < 1.0f) destroyPlane(o, (int)k, o.fm.pos, "Shot up");
                    keep = false;
                }
            }
            if (b.tracer) particles_.aircraftTracer(h.hit ? h.point : from + step, b.v, std::clamp(len * 1.45f, 14.0f, 46.0f), b.explosive);
            if (h.hit && keep) {
                keep = false;
                ++airStats_.hits;
                Destruction& D = sim_->destruction();
                if (VoxelBody* vb = D.bodyFromUserData(h.body)) {
                    sim_->physics().bi().AddImpulse(vb->body, toJ(dir * (b.energy * 0.004f)), toJR(h.point));
                    D.damageBody(vb->id, h.point + dir * 0.1f, b.explosive ? 0.35f : 0.2f, b.explosive ? 0.8f : 0.45f);
                } else if (int pi = props_.instanceFromUserData(h.body); pi >= 0) {
                    props_.convert((uint32_t)pi, D, sim_->physics(), dir * 4.0f, rng_.unitSphere());
                } else if (h.terrain) {
                    particles_.dust(h.point, b.explosive ? 0.6f : 0.4f, rgba(0.62f, 0.55f, 0.45f, 1), 3);
                    if (sand_) sand_->crater(h.point.x, h.point.z, b.explosive ? 0.35f : 0.22f, b.explosive ? 0.08f : 0.04f);
                } else {
                    D.bulletHit(h.point, dir, b.energy);
                    particles_.sparks(h.point, h.normal, 3, 3.0f);
                }
                if (b.explosive && (i % 3) == 0) explodeAt(h.point, 0.55f, 0.45f);
            }
        }
        b.p = from + step;
        if (keep) bullets_[w++] = b;
    }
    bullets_.resize(w);
}

void Game::applyLoadout(Plane& p) {
    int aimCount = 0, gbuCount = 0;
    for (int i = 0; i < 4; ++i) {
        p.pylonSlot[i] = av_.pylonSlot[i];
        p.pylonLive[i] = av_.pylonSlot[i];
        av_.pylonLive[i] = av_.pylonSlot[i];
        if (av_.pylonSlot[i] == 1) ++aimCount;
        else if (av_.pylonSlot[i] == 2) ++gbuCount;
    }
    av_.aim9Left = aimCount;
    p.bombsLeft = gbuCount;
    av_.flaresLeft = av_.flarePack;
    p.fm.payload = aimCount * 85.0f + gbuCount * 227.0f + av_.flarePack * 0.25f;
    if (aimCount == 0) {
        av_.seekerOn = false;
        if (gbuCount > 0) av_.secWeapon = 1;
    } else if (gbuCount == 0) {
        av_.secWeapon = 0;
    }
    audio_->play2D(SND_UI_CLICK, 0.75f, 1.05f);
}

void Game::launchAim9(Plane& p, int index) {
    if (av_.aim9Left <= 0) return;
    --av_.aim9Left;
    av_.aim9Cd = 0.55f;
    const AircraftParts& P = acParts_[p.type];
    static const int kGbuIdx[4] = {0, 2, 3, 1};
    static const Vec3 kJetPylonPos[4] = {{-3.45f, -0.34f, -1.05f}, {-1.85f, -0.38f, -0.35f}, {1.85f, -0.38f, -0.35f}, {3.45f, -0.34f, -1.05f}};
    int firedSlot = -1;
    for (int k = 0; k < 4; ++k) if (p.pylonLive[k] == 1) { firedSlot = k; p.pylonLive[k] = 0; av_.pylonLive[k] = 0; break; }
    Vec3 localPos = Vec3((av_.aim9Left % 2 == 0) ? -3.45f : 3.45f, -0.34f, -1.05f);
    if (firedSlot >= 0) {
        int gi = kGbuIdx[firedSlot];
        localPos = (P.hasExtractedGbu && P.gbuMeshes[gi] >= 0) ? P.gbuOffsets[gi] : kJetPylonPos[firedSlot];
    }
    Aim9Missile m;
    m.p = p.fm.worldPoint(localPos + Vec3(0.0f, 0.0f, 0.6f));
    m.v = p.fm.vel + p.fm.forward() * 95.0f;
    m.plane = index;
    m.targetPlane = av_.aim9Target;
    m.life = 0.0f;
    m.motor = 3.2f;
    missiles_.push_back(m);
    p.fm.payload = std::max(0.0f, p.fm.payload - 85.0f);
    audio_->play(SND_AIM9_LAUNCH, m.p, 1.0f, rng_.range(0.96f, 1.04f), SndCat::Effects, 30.0f);
    camShakeAir_ = std::max(camShakeAir_, 0.25f);
    if (av_.aim9Left <= 0) av_.seekerOn = false;
}

void Game::launchFlares(Plane& p) {
    if (av_.flaresLeft <= 0) return;
    int burst = std::min(2, av_.flaresLeft);
    av_.flaresLeft -= burst;
    av_.flareCd = 0.22f;
    for (int i = 0; i < burst; ++i) {
        float side = (i == 0) ? -1.4f : 1.4f;
        FlareObj f;
        f.p = p.fm.worldPoint(Vec3(side, -0.55f, -3.2f));
        f.v = p.fm.vel * 0.85f + p.fm.right() * (side * 14.0f) - p.fm.up() * 11.0f;
        f.life = 0.0f;
        f.maxLife = 3.2f;
        f.emitAccum = 0.0f;
        flares_.push_back(f);
    }
    audio_->play(SND_FLARE_POP, p.fm.pos, 0.88f, rng_.range(0.94f, 1.06f), SndCat::Effects, 18.0f);
}

void Game::updateMissilesAndFlares(float dt) {
    // 1. Update AIM-9M Sidewinder Missiles (Mach 2.5 motor + 18G Proportional Navigation)
    const float sea = sim_->data().terrain.seaLevel;
    size_t mw = 0;
    for (size_t i = 0; i < missiles_.size(); ++i) {
        Aim9Missile m = missiles_[i];
        m.life += dt;
        Vec3 from = m.p;
        float sp = length(m.v);
        Vec3 dir = sp > 1.0f ? m.v / sp : Vec3(0, 0, 1);

        // Rocket booster thrust up to ~860 m/s (Mach 2.5)
        if (m.motor > 0.0f) {
            m.motor -= dt;
            if (sp < 860.0f) m.v = m.v + dir * (310.0f * dt);
            particles_.rocketTrail(m.p, dir, false, false);
        } else {
            m.v = m.v * (1.0f - 0.14f * dt);
            m.v.y -= 9.81f * dt;
        }

        // IR Heat-Seeking Guidance onto target aircraft
        if (m.targetPlane >= 0 && m.targetPlane < (int)planes_.size() && m.life > 0.22f) {
            Plane& tgt = planes_[m.targetPlane];
            if (!tgt.wreck) {
                Vec3 toT = tgt.fm.pos - from;
                float distT = length(toT);
                if (distT < 15.0f) {
                    tgt.fm.damageWings = 1.0f; tgt.fm.damageEngine = 1.0f; tgt.fm.destroyed = true;
                    destroyPlane(tgt, m.targetPlane, tgt.fm.pos, "Shot down by AIM-9M");
                    explodeAt(tgt.fm.pos, 6.0f, 1.5f);
                    continue;
                }
                if (distT > 1.0f && sp > 25.0f) {
                    Vec3 desDir = normalize(toT + tgt.fm.vel * std::clamp(distT / sp, 0.0f, 2.5f));
                    Vec3 lat = desDir - dir * dot(desDir, dir);
                    float ll = length(lat);
                    if (ll > 1e-4f) {
                        float maxA = 180.0f; // ~18 G agile Sidewinder fin turn
                        m.v = m.v + (lat / ll) * (std::min(maxA, ll * sp * 4.5f) * dt);
                    }
                }
            }
        }

        Vec3 step = m.v * dt;
        float len = length(step);
        bool keep = m.life < 14.0f && len > 0.01f;
        if (keep) {
            Vec3 sdir = step / len;
            AimHit h = aim(from, sdir, len, m.plane);
            if (!h.hit && from.y > sea && from.y + step.y <= sea && sim_->terrain().height(from.x, from.z) < sea) {
                particles_.splash(Vec3(from.x, sea, from.z), 2.5f);
                keep = false;
            } else if (h.hit) {
                explodeAt(h.point, 5.5f, 1.45f);
                keep = false;
            }
        }
        m.p = from + step;
        if (keep) missiles_[mw++] = m;
    }
    missiles_.resize(mw);

    // 2. Update Countermeasure Flares (Incandescent Houdini fire + volumetric smoke + Ray Dream V3 dynamic lights!)
    size_t fw = 0;
    for (size_t i = 0; i < flares_.size(); ++i) {
        FlareObj f = flares_[i];
        f.life += dt;
        f.v.y -= 9.81f * dt;
        f.v = f.v * (1.0f - 0.85f * dt);
        f.p = f.p + f.v * dt;
        f.emitAccum += dt;
        if (f.emitAccum >= 0.032f) {
            f.emitAccum = 0.0f;
            particles_.flareTrail(f.p, f.v);
        }
        if (f.life < f.maxLife && f.p.y > sea) flares_[fw++] = f;
    }
    flares_.resize(fw);
}

void Game::updateBombs(float dt) {
    if (bombs_.empty()) return;
    const float sea = sim_->data().terrain.seaLevel;
    size_t w = 0;
    for (size_t i = 0; i < bombs_.size(); ++i) {
        Bomb b = bombs_[i];
        b.life += dt;
        Vec3 from = b.p;
        // Mk 82: Cd ~0.3 on 0.057 m2, 227 kg
        float rho = isa(std::max(0.0f, from.y)).rho;
        float sp = length(b.v);
        b.v = b.v + Vec3(0, -9.81f, 0) * dt - b.v * (0.5f * rho * 0.3f * 0.057f / 227.0f * sp * dt);
        // Active Laser-Guided GBU Fin Steering (Proportional Navigation toward laserTarget)
        if (b.guided && b.life > 0.35f) {
            if (myPlane_ == b.plane && laserLocked_) b.targetPos = laserTarget_;
            Vec3 toT = b.targetPos - from;
            float distT = length(toT);
            if (distT > 4.0f && sp > 15.0f) {
                Vec3 velDir = b.v / sp;
                // Desired velocity vector steers directly onto the laser spot with gravity lead compensation
                float tgo = std::clamp(distT / std::max(30.0f, sp), 0.1f, 18.0f);
                Vec3 aimVec = toT + Vec3(0, 0.35f * 9.81f * tgo * tgo * std::clamp(distT / 600.0f, 0.0f, 1.0f), 0);
                Vec3 desDir = normalize(aimVec);
                Vec3 latErr = desDir - velDir * dot(desDir, velDir);
                float errLen = length(latErr);
                if (errLen > 1e-4f) {
                    float maxTurnA = 44.0f; // ~4.5 G aerodynamic fin authority
                    Vec3 steer = (latErr / errLen) * std::min(maxTurnA, errLen * sp * 2.6f);
                    b.v += steer * dt;
                }
                // Maintain clean supersonic/transonic glide energy
                float newSp = length(b.v);
                if (newSp > 1e-3f && newSp < 110.0f) b.v = b.v * (std::min(110.0f, newSp + 14.0f * dt) / newSp);
                if (std::fmod(b.life, 0.05f) < dt) {
                    particles_.dust(from, 0.28f, rgba(0.92f, 0.95f, 1.0f, 0.35f), 1);
                }
            }
        }
        Vec3 step = b.v * dt;
        float len = length(step);
        Vec3 dir = len > 1e-4f ? step / len : Vec3(0, -1, 0);
        AimHit h = aim(from, dir, len, b.plane);
        bool boom = h.hit && (b.life > 0.18f || h.terrain);
        Vec3 at = h.point;
        if (!boom && from.y + step.y <= sea && sim_->terrain().height(from.x, from.z) < sea) { boom = true; at = Vec3(from.x, sea, from.z); }
        if (!boom && b.life > 90.0f) { b.life = 1e9f; }
        if (boom) {
            ++airStats_.bombHits;
            if (b.voice) audio_->stopVoice(b.voice, 0.05f);
            if (at.y <= sea + 0.1f && sim_->terrain().height(at.x, at.z) < sea) {
                particles_.splash(at, 6.0f);
                particles_.explosion(at, 3.0f);
                audio_->play(SND_EXPLOSION_LARGE, at, 1.0f, 0.7f);
            } else {
                explodeAt(at, b.guided ? 11.5f : 9.5f, b.guided ? 3.2f : 2.8f);
            }
            float dc = length(at - camPos_);
            shake(std::clamp(90.0f / std::max(15.0f, dc), 0.0f, 0.9f));
            if (myPlane_ >= 0 && length(planes_[myPlane_].fm.pos - at) < 60.0f && myPlane_ != b.plane) {}
            continue;
        }
        if (b.voice) audio_->setVoice(b.voice, from + step, 0.5f, 1.0f);
        b.p = from + step;
        if (b.life < 120.0f) bombs_[w++] = b;
    }
    bombs_.resize(w);
}

// Pinpoint-accurate CCIP Bomb Sight: matches dropBomb() spawn point/velocity & updateBombs() 60 Hz physics 1:1!
Vec3 Game::ccipPoint(const Plane& p, bool& valid) const {
    valid = false;
    const AircraftDef& d = acDefs_[p.type];
    const AircraftParts& P = acParts_[p.type];
    Vec3 pos = p.fm.pos - p.fm.up() * 0.8f;
    if (!d.bombs.empty() && p.bombsLeft > 0) {
        const BombBay& bay = d.bombs[0];
        int i = bay.count - p.bombsLeft;
        if (P.hasExtractedGbu && i >= 0 && i < 4 && P.gbuMeshes[i] >= 0) {
            pos = p.fm.worldPoint(P.gbuOffsets[i] - Vec3(0.0f, 0.12f, 0.0f));
        } else {
            float x = bay.count <= 6 ? ((float)i - (bay.count - 1) * 0.5f) * bay.spacing : (float)((i % 2) * 2 - 1) * 0.4f;
            float z = bay.count <= 6 ? 0.0f : ((float)(i / 2 % 7) - 3.0f) * bay.spacing;
            pos = p.fm.worldPoint(bay.pos + Vec3(x, -0.3f, z));
        }
    }
    Vec3 v = p.fm.vel - p.fm.up() * 1.8f;
    const float dt = 1.0f / 60.0f; // exact match to updateBombs() 60 Hz step!
    const TerrainSystem& T = sim_->terrain();
    float sea = sim_->data().terrain.seaLevel;
    float tSim = 0.0f;
    for (int i = 0; i < 3600; ++i) {
        tSim += dt;
        float sp = length(v);
        float rho = isa(std::max(0.0f, pos.y)).rho;
        v = v + Vec3(0, -9.81f, 0) * dt - v * (0.5f * rho * 0.3f * 0.057f / 227.0f * sp * dt);
        Vec3 n = pos + v * dt;
        Vec3 stepD = n - pos;
        float stepL = length(stepD);
        // Check voxel buildings/props after exact 0.18 s arming delay (matches updateBombs!)
        if (tSim > 0.18f && stepL > 1e-4f) {
            VoxelHit vh = sim_->voxels().raycast(pos, stepD / stepL, stepL);
            if (vh.hit) {
                valid = true;
                return vh.point();
            }
        }
        // Exact linear interpolation when crossing terrain or sea level (eliminates overshoot drift!)
        float g0 = std::max(T.height(pos.x, pos.z), sea);
        float g1 = std::max(T.height(n.x, n.z), sea);
        if (n.y <= g1) {
            float d0 = pos.y - g0;
            float d1 = n.y - g1;
            float frac = (d0 - d1) > 1e-4f ? std::clamp(d0 / (d0 - d1), 0.0f, 1.0f) : 1.0f;
            Vec3 hitP = pos + stepD * frac;
            hitP.y = std::max(T.height(hitP.x, hitP.z), sea);
            valid = true;
            return hitP;
        }
        pos = n;
    }
    return pos;
}

// ----------------------------------------------------------------- camera --

void Game::updateAircraftCamera(float dt) {
    Plane& p = planes_[myPlane_];
    const AircraftDef& d = acDefs_[p.type];
    const AircraftParts& parts = acParts_[p.type];
    bool mouseAim = settings_.gameplay.flightControl == 0;
    Vec3 f = p.fm.forward(), u = p.fm.up();
    // Smooth, rock-steady flight camera (no annoying constant buffet jitter; only subtle damped explosion recoil)
    camShakeAir_ *= std::exp(-dt * 10.0f);
    shakeTime_ += dt;
    float sh = std::min(0.22f, camShakeAir_ * 0.25f + trauma_ * trauma_ * 0.35f);
    trauma_ = std::max(0.0f, trauma_ - dt * 0.9f);
    flash_ = std::max(0.0f, flash_ - dt * 3.0f);
    Vec3 jitter(std::sin(shakeTime_ * 41.0f) * 0.6f + std::sin(shakeTime_ * 93.0f) * 0.4f, std::sin(shakeTime_ * 37.0f + 1.0f) * 0.6f + std::sin(shakeTime_ * 71.0f) * 0.4f, 0);
    auto rotY = [](const Vec3& v, float a) { return Vec3(v.x * std::cos(a) + v.z * std::sin(a), v.y, -v.x * std::sin(a) + v.z * std::cos(a)); };
    if (tpodOn_) {
        Vec3 podPos = p.fm.worldPoint(Vec3(0.0f, -0.78f, 2.1f));
        Vec3 podDir = normalize(Vec3(std::sin(tpodYaw_) * std::cos(tpodPitch_), std::sin(tpodPitch_), std::cos(tpodYaw_) * std::cos(tpodPitch_)));
        Vec3 podR   = cross(podDir, Vec3(0, 1, 0));
        if (length(podR) < 1e-4f) podR = Vec3(1, 0, 0);
        else podR = normalize(podR);
        camPos_ = podPos;
        camFwd_ = podDir;
        camUp_  = normalize(cross(podR, podDir));
    } else if (airCam_ == 1) {
        // cockpit: the pilot's head, looking along the nose (mouse aim: towards the aim direction)
        Vec3 eye = p.fm.worldPoint(d.eye);
        Vec3 look;
        if (mouseAim) look = aimDir_;
        else look = f;
        // free look in the aircraft's frame
        Vec3 r = normalize(cross(look, u));
        Vec3 up = normalize(cross(r, look));
        Vec3 l2 = normalize(look * std::cos(headYaw_) - r * std::sin(headYaw_));
        Vec3 r2 = normalize(cross(l2, up));
        Vec3 l3 = normalize(l2 * std::cos(headPitch_) + up * std::sin(headPitch_));
        camFwd_ = normalize(l3 + (r2 * jitter.x + up * jitter.y) * sh * 0.01f);
        camUp_ = normalize(cross(r2, camFwd_));
        if (dot(camUp_, up) < 0) camUp_ = camUp_ * -1.0f;
        camPos_ = eye + u * (-0.02f * std::clamp(p.fm.gLoad - 1.0f, -3.0f, 9.0f));   // the head sags under G
    } else {
        float dist = parts.radius * 1.9f + 6.0f, height = parts.radius * 0.28f + 1.5f;
        Vec3 dir;
        if (mouseAim) dir = aimDir_;
        else {
            Vec3 vdir = p.fm.tas() > 20.0f ? normalize(p.fm.vel) : f;
            dir = normalize(f * 0.6f + vdir * 0.4f);
        }
        dir = rotY(dir, headYaw_);
        Vec3 side = normalize(cross(dir, Vec3(0, 1, 0)));
        dir = normalize(dir * std::cos(headPitch_) + normalize(cross(side, dir)) * std::sin(headPitch_));
        Vec3 upRef = mouseAim ? Vec3(0, 1, 0) : normalize(Vec3(0, 1, 0) * 0.6f + u * 0.4f);
        chaseUp_ = normalize(lerp(chaseUp_, upRef, 1.0f - std::exp(-dt * 4.0f)));
        // Decoupled MouseFlight camera rig + shared render-smoothed aircraft pose (0.00% micro-jitter!):
        // Both camera AND aircraftFrame() read the EXACT same camSmoothPos / camSmoothRot!
        if (!p.camSmoothInit || length(p.fm.pos - p.camSmoothPos) > 45.0f) {
            p.camSmoothPos = p.fm.pos;
            p.camSmoothRot = p.fm.rot;
            chaseDir_ = dir;
            p.camSmoothInit = true;
        } else {
            // Smooth 60Hz->FPS step discontinuities uniformly for BOTH plane & camera together!
            float kp = 1.0f - std::exp(-dt * 38.0f);
            p.camSmoothPos = lerp(p.camSmoothPos, p.fm.pos, kp);
            { Quat qa = p.camSmoothRot, qb = p.fm.rot; if (qa.x*qb.x + qa.y*qb.y + qa.z*qb.z + qa.w*qb.w < 0.0f) { qb.x=-qb.x; qb.y=-qb.y; qb.z=-qb.z; qb.w=-qb.w; } p.camSmoothRot = normalize(Quat(qa.x+(qb.x-qa.x)*kp, qa.y+(qb.y-qa.y)*kp, qa.z+(qb.z-qa.z)*kp, qa.w+(qb.w-qa.w)*kp)); }
        }
        if (mouseAim && settings_.gameplay.flightRealism == 0) {
            if (!p.mouseRig.initialized) p.mouseRig.reset(f);
            p.mouseRig.updateCameraRig(dt, headYaw_, headPitch_);
            chaseDir_ = p.mouseRig.camDir;
            chaseUp_  = p.mouseRig.camUp;
        } else {
            float kd = 1.0f - std::exp(-dt * (mouseAim ? 14.0f : 9.0f));
            chaseDir_ = normalize(lerp(chaseDir_, dir, kd));
        }
        chasePos_ = p.camSmoothPos - chaseDir_ * dist + chaseUp_ * height;
        float g = std::max(sim_->terrain().height(chasePos_.x, chasePos_.z), sim_->data().terrain.seaLevel) + 0.6f;
        chasePos_.y = std::max(chasePos_.y, g);
        camPos_ = chasePos_;
        Vec3 aimAt = p.camSmoothPos + chaseDir_ * (dist * 0.6f) + chaseUp_ * (height * 0.45f);
        camFwd_ = normalize(aimAt - camPos_);
        Vec3 rr = normalize(cross(camFwd_, chaseUp_));
        camUp_ = normalize(cross(rr, camFwd_));
    }
    audio_->setListener(camPos_, camFwd_, camUp_);
}

// ------------------------------------------------------------------ frame --

void Game::aircraftFrame() {
    FrameData& F = frame_;
    F.meshBank = &meshBank_;
    float night = F.light.night;
    for (size_t pi = 0; pi < planes_.size(); ++pi) {
        Plane& p = planes_[pi];
        const AircraftDef& d = acDefs_[p.type];
        const AircraftParts& P = acParts_[p.type];
        float dist = length(p.fm.pos - camPos_);
        if (dist > 6000.0f) continue;
        if (p.wreck) {
            // Physical Jolt VoxelBody chunks render the wreckage — emit smoke/fire from the live body!
            if (p.wreckTimer >= 0 && p.wreckTimer < 35.0f) {
                p.smokeTimer -= frame_.dt;
                if (p.smokeTimer <= 0) {
                    p.smokeTimer = 0.08f;
                    float fade = 1.0f - p.wreckTimer / 35.0f;
                    Vec3 fp = p.hasScorch ? p.scorchPos : p.fm.pos;
                    particles_.flame(fp + rng_.unitSphere() * 0.85f, Vec3(0, 1, 0), 1.0f + 1.2f * fade);
                    particles_.smokePuff(fp + Vec3(0, 1.2f, 0) + rng_.unitSphere() * 0.9f, 1.8f + 1.8f * fade, 0.78f);
                }
                LightSource L;
                L.p = p.fm.pos + Vec3(0, 2, 0);
                L.radius = 25.0f;
                float fl = 0.8f + 0.2f * std::sin((float)time_ * 17.0f) * std::sin((float)time_ * 5.3f);
                L.color = Vec3(1.0f, 0.5f, 0.2f) * (5.0f * fl * (1.0f - p.wreckTimer / 35.0f));
                F.lightSources.push_back(L);
            }
            continue;
        }
        bool inside = (int)pi == myPlane_ && airCam_ == 1;
        Vec3 drawPos = ((int)pi == myPlane_ && p.camSmoothInit && airCam_ == 0) ? p.camSmoothPos : p.fm.pos;
        Quat drawRot = ((int)pi == myPlane_ && p.camSmoothInit && airCam_ == 0) ? p.camSmoothRot : p.fm.rot;
        Mat4 M = Mat4::translation(drawPos) * Mat4::rotation(drawRot);
        Vec3 tint(1, 1, 1);
        auto put = [&](int mesh, const Mat4& m, const Vec3& t, float em = 0, float alpha = 1) {
            if (mesh < 0) return;
            MeshDraw md;
            md.mesh = mesh;
            md.model = m;
            md.tint = t;
            md.emissive = em;
            md.alpha = alpha;
            F.meshes.push_back(md);
        };
        put(P.fuselage, M, tint);
        if (!p.wreck) put(P.canopy, M, Vec3(1, 1, 1), 0, inside ? 0.12f : 0.55f);
        // surfaces and control surfaces
        for (size_t i = 0; i < P.panels.size() && i < d.surfaces.size(); ++i) {
            const auto& pn = P.panels[i];
            const Surface& s = d.surfaces[i];
            if (p.wreck && s.tail && (pi + i) % 2) continue;   // the wreck lost bits
            put(pn.fixed, M, tint);
            if (pn.moving < 0) continue;
            float dRad = 0;
            if (pn.flapDeg > 0) dRad = p.fm.flaps * pn.flapDeg * kDeg2Rad;
            else {
                float cmd = s.control == Ctl::Aileron ? p.fm.ail : s.control == Ctl::Elevator ? p.fm.elev : p.fm.rud;
                float dl = s.ctlSign * cmd;
                dRad = (dl > 0 ? s.dmaxDown : s.dmaxUp) * dl * kDeg2Rad;
            }
            // trailing edge towards -normal for a positive deflection
            float sgn = dot(cross(pn.hingeAxis, Vec3(0, 0, -1)), pn.normal) > 0 ? -1.0f : 1.0f;
            Mat4 H = M * Mat4::translation(pn.hingeA) * Mat4::rotation(Quat::axisAngle(pn.hingeAxis, sgn * dRad));
            put(pn.moving, H, tint);
        }
        // engines
        float thr = p.wreck ? 0.0f : p.in.throttle;
        float ab = std::clamp((thr - 1.0f) / 0.1f, 0.0f, 1.0f) * p.fm.spool;
        float noseZ = -1e9f, tailZ = 1e9f;
        for (const auto& s : d.fuselage) { noseZ = std::max(noseZ, s.z); tailZ = std::min(tailZ, s.z); }
        for (const Engine& e : d.engines) {
            if (e.type == Engine::Type::Piston) {
                Vec3 hub(e.pos.x, e.pos.y, noseZ + 0.12f);
                put(P.spinner, M * Mat4::translation(hub + Vec3(0, 0, 0.1f)), tint);
                float rpmF = p.propBroken ? 0.0f : std::clamp(p.fm.rpm / std::max(1.0f, e.rpmMax), 0.0f, 1.0f);
                float bladeA = rpmF > 0.35f ? 0.35f : 1.0f;
                for (int b = 0; b < e.blades; ++b) {
                    float a = p.fm.propAngle * (float)e.propSpin + b * 2.0f * kPi / e.blades;
                    if (p.propBroken) {
                        // War Thunder-style bent & crumpled propeller blades after ground strike
                        float bend = 0.92f + 0.18f * (float)(b % 2);
                        float lenS = 0.54f + 0.09f * (float)((b + 1) % 2);
                        Mat4 B = M * Mat4::translation(hub - Vec3(0, 0, 0.1f))
                                   * Mat4::rotationZ(a)
                                   * Mat4::rotationX(bend)
                                   * Mat4::scale(Vec3(0.85f, lenS, 1.0f));
                        put(P.blade, B, Vec3(0.58f, 0.58f, 0.60f), 0, 1.0f);
                    } else {
                        put(P.blade, M * Mat4::translation(hub - Vec3(0, 0, 0.1f)) * Mat4::rotationZ(a), tint, 0, p.wreck ? 1.0f : bladeA);
                    }
                }
                if (rpmF > 0.25f && !p.wreck && !p.propBroken) put(P.propDisc, M * Mat4::translation(hub - Vec3(0, 0, 0.1f)), Vec3(0.25f, 0.25f, 0.25f), 0, 0.10f + 0.08f * rpmF);
            } else {
                bool pod = std::fabs(e.pos.x) > 1.0f;
                Vec3 noz;
                if (pod) {
                    float len = 4.8f, rad = e.nozzleR * 1.45f;
                    put(P.nacelle, M * Mat4::translation(e.pos) * Mat4::scale(Vec3(rad, rad, len)), tint);
                    put(P.pylon, M * Mat4::translation(e.pos + Vec3(0, rad * 0.7f, 0.4f)) * Mat4::scale(Vec3(1, 1.3f, 2.8f)), tint);
                    noz = e.pos + Vec3(0, 0, -len * 0.5f + 0.1f);
                } else {
                    noz = Vec3(e.pos.x, e.pos.y, tailZ + 0.45f);
                }
                put(P.nozzle, M * Mat4::translation(noz) * Mat4::scale(Vec3(e.nozzleR, e.nozzleR, 0.9f)), tint);
                if (!p.wreck && (ab > 0.02f || p.fm.spool > 0.25f)) {
                    float f1 = 0.93f + 0.07f * std::sin((float)time_ * 68.0f + (float)pi);
                    float f2 = 0.90f + 0.10f * std::cos((float)time_ * 115.0f + (float)pi * 2.1f);
                    float len = ab > 0.02f ? (3.2f + 3.4f * ab) * f1 : 0.85f * p.fm.spool;
                    float r   = e.nozzleR * (ab > 0.02f ? (0.92f + 0.12f * ab) : 0.72f);
                    // Layer 1: Outer translucent orange-gold supersonic flame envelope
                    Vec3 outerCol = ab > 0.02f ? Vec3(1.0f, 0.52f, 0.16f) : Vec3(0.95f, 0.38f, 0.12f);
                    float outerEm = ab > 0.02f ? (10.5f * ab * f1) : 0.9f;
                    put(P.flame, M * Mat4::translation(noz - Vec3(0, 0, 0.55f)) * Mat4::scale(Vec3(r, r, len)),
                        outerCol, outerEm, ab > 0.02f ? 0.42f : 0.16f);
                    if (ab > 0.04f) {
                        // Layer 2: Electric blue-white inner supersonic core
                        if (P.flameCore >= 0) {
                            put(P.flameCore, M * Mat4::translation(noz - Vec3(0, 0, 0.45f)) * Mat4::scale(Vec3(r * 0.78f, r * 0.78f, len * 0.76f * f2)),
                                Vec3(0.58f, 0.82f, 1.0f), 19.0f * ab * f2, 0.68f);
                        }
                        // Layer 3: 4 Pulsing Mach Shock Diamonds along exhaust centerline
                        if (P.flameDiamond >= 0) {
                            for (int dIdx = 0; dIdx < 4; ++dIdx) {
                                float frac = 0.16f + (float)dIdx * 0.18f;
                                float zOff = 0.55f + len * frac;
                                float dScale = r * (0.62f - (float)dIdx * 0.10f) * f2;
                                float dLen   = 0.38f + 0.22f * ab;
                                Vec3 dCol    = (dIdx < 2) ? Vec3(0.85f, 0.94f, 1.0f) : Vec3(1.0f, 0.85f, 0.55f);
                                put(P.flameDiamond, M * Mat4::translation(noz - Vec3(0, 0, zOff)) * Mat4::scale(Vec3(dScale, dScale, dLen)),
                                    dCol, (26.0f - (float)dIdx * 4.0f) * ab, 0.85f);
                            }
                        }
                        // Dynamic flickering exhaust illumination on tail & tarmac
                        LightSource L;
                        L.p = p.fm.worldPoint(noz - Vec3(0, 0, 2.2f));
                        L.radius = 38.0f;
                        L.color = Vec3(1.0f, 0.60f, 0.28f) * (8.5f * ab * f1);
                        F.lightSources.push_back(L);
                    }
                }
            }
        }
        // landing gear (retracts: mains fold inwards, nose / tail gear fold backwards)
        if (p.fm.gear > 0.02f) {
            for (size_t g = 0; g < d.gear.size(); ++g) {
                const Gear& gr = d.gear[g];
                if (g < p.fm.gearBroken.size() && p.fm.gearBroken[g]) continue;
                if (!gr.retract && p.fm.gear < 0.02f) continue;
                float comp = g < p.fm.strutCompression.size() ? p.fm.strutCompression[g] : 0.0f;
                float L = std::max(0.15f, gr.rest - comp);
                float fold = (1.0f - p.fm.gear) * kPi * 0.5f;
                Quat q = std::fabs(gr.pos.x) > 0.3f ? Quat::axisAngle(Vec3(0, 0, gr.pos.x > 0 ? 1.0f : -1.0f), -fold)
                                                    : Quat::axisAngle(Vec3(1, 0, 0), fold);
                Mat4 G = M * Mat4::translation(gr.pos) * Mat4::rotation(q);
                put(P.strut, G * Mat4::scale(Vec3(std::max(1.0f, gr.radius * 2.0f), L, std::max(1.0f, gr.radius * 2.0f))), tint);
                put(P.wheel, G * Mat4::translation(Vec3(0, -L, 0)) * Mat4::scale(Vec3(gr.width, gr.radius, gr.radius)), tint);
            }
        }
        // Live 3D Under-Wing Pylon Ordnance (persists when parked / exited! Exact AircraftMesh hardpoint mapping!)
        bool isJetDraw = !d.engines.empty() && d.engines[0].type != Engine::Type::Piston;
        if (isJetDraw && !p.wreck) {
            static const int kGbuIdx[4] = {0, 2, 3, 1}; // L-Outer, L-Inner, R-Inner, R-Outer -> exact extracted F-16 pylon offsets!
            static const Vec3 kJetPylonPos[4] = {
                {-3.45f, -0.34f, -1.05f}, // Pylon 0: L-Outer
                {-1.85f, -0.38f, -0.35f}, // Pylon 1: L-Inner
                { 1.85f, -0.38f, -0.35f}, // Pylon 2: R-Inner
                { 3.45f, -0.34f, -1.05f}  // Pylon 3: R-Outer
            };
            for (int i = 0; i < 4; ++i) {
                int st = p.pylonLive[i];
                int gi = kGbuIdx[i];
                Vec3 pylonPos = (P.hasExtractedGbu && P.gbuMeshes[gi] >= 0) ? P.gbuOffsets[gi] : kJetPylonPos[i];
                if (st == 1 && P.aim9 >= 0) {
                    put(P.aim9, M * Mat4::translation(pylonPos), Vec3(1, 1, 1));
                } else if (st == 2) {
                    if (P.hasExtractedGbu && P.gbuMeshes[gi] >= 0) {
                        put(P.gbuMeshes[gi], M * Mat4::translation(P.gbuOffsets[gi]), Vec3(1, 1, 1));
                    } else if (P.bomb >= 0) {
                        put(P.bomb, M * Mat4::translation(pylonPos), Vec3(1, 1, 1));
                    }
                }
            }
            // 3D Translucent Prandtl-Glauert Mach Vapor Cone (War Thunder transonic shock cone at Mach 0.93..1.07!)
            float mach = p.fm.mach();
            if (!p.fm.onGround() && mach >= 0.93f && mach <= 1.07f && P.vaporCone >= 0) {
                float cs = std::clamp(1.0f - std::fabs(mach - 1.0f) / 0.07f, 0.0f, 1.0f);
                float sc = 0.72f + 0.36f * cs;
                put(P.vaporCone, M * Mat4::scale(Vec3(sc, sc, 0.85f + 0.25f * cs)),
                    Vec3(0.97f, 0.99f, 1.00f), 0.25f * cs, std::clamp(0.46f * cs, 0.04f, 0.46f));
            }
        } else if (!d.bombs.empty() && d.bombs[0].count <= 6 && !p.wreck) {
            const BombBay& bay = d.bombs[0];
            for (int i = bay.count - p.bombsLeft; i < bay.count; ++i) {
                if (P.hasExtractedGbu && i >= 0 && i < 4 && P.gbuMeshes[i] >= 0) {
                    put(P.gbuMeshes[i], M * Mat4::translation(P.gbuOffsets[i]), Vec3(1, 1, 1));
                } else {
                    float x = ((float)i - (bay.count - 1) * 0.5f) * bay.spacing;
                    put(P.bomb, M * Mat4::translation(bay.pos + Vec3(x, 0, 0)), Vec3(1, 1, 1));
                }
            }
        }
        // lights: navigation (red left, green right, white tail), anti-collision strobe, landing light
        if (!p.wreck && P.navLights.size() == 3) {
            bool lit = p.occupied || p.fm.rpm > 1.0f || p.fm.spool > 0.1f || night > 0.3f;
            if (lit) {
                const Vec3 cols[3] = {Vec3(1.0f, 0.08f, 0.05f), Vec3(0.1f, 1.0f, 0.2f), Vec3(1, 1, 1)};
                for (int k = 0; k < 3; ++k) {
                    put(P.navLight, M * Mat4::translation(P.navLights[k]) * Mat4::scale(Vec3(0.09f)), cols[k], 4.0f);
                    if (dist < 400.0f) {
                        LightSource L;
                        L.p = p.fm.worldPoint(P.navLights[k]);
                        L.radius = 5.0f;
                        L.color = cols[k] * 0.6f;
                        F.lightSources.push_back(L);
                    }
                }
                float ph = std::fmod((float)time_ + pi * 0.37f, 1.3f);
                if (ph < 0.07f) {
                    Vec3 sp = P.navLights[2] + Vec3(0, 0.15f, 0);
                    put(P.navLight, M * Mat4::translation(sp) * Mat4::scale(Vec3(0.14f)), Vec3(1, 1, 1), 20.0f);
                    LightSource L;
                    L.p = p.fm.worldPoint(sp);
                    L.radius = 25.0f;
                    L.color = Vec3(3, 3, 3);
                    F.lightSources.push_back(L);
                }
            }
            if (p.fm.gear > 0.9f && (p.occupied || p.fm.tas() > 5.0f) && night > 0.15f) {
                LightSource L;
                L.p = p.fm.worldPoint(Vec3(0, -0.4f, noseZ * 0.6f));
                Vec3 dir = normalize(p.fm.forward() - p.fm.up() * 0.12f);
                L.p = L.p + dir * 1.0f;
                L.dir = dir;
                L.radius = 160.0f;
                L.spotCos = 0.95f;
                L.color = Vec3(1.0f, 0.95f, 0.85f) * 14.0f;
                F.lightSources.push_back(L);
            }
        }
        // the burning wreck
        if (p.wreck && p.wreckTimer >= 0 && p.wreckTimer < 40.0f) {
            p.smokeTimer -= frame_.dt;
            if (p.smokeTimer <= 0) {
                p.smokeTimer = 0.08f;
                float fade = 1.0f - p.wreckTimer / 40.0f;
                particles_.flame(p.fm.pos + rng_.unitSphere() * P.radius * 0.25f, Vec3(0, 1, 0), 1.5f + 2.0f * fade);
                particles_.smokePuff(p.fm.pos + Vec3(0, 2, 0) + rng_.unitSphere() * 2.0f, 3.0f + 3.0f * fade, 0.85f);
            }
            LightSource L;
            L.p = p.fm.pos + Vec3(0, 2, 0);
            L.radius = 25.0f;
            float fl = 0.8f + 0.2f * std::sin((float)time_ * 17.0f) * std::sin((float)time_ * 5.3f);
            L.color = Vec3(1.0f, 0.5f, 0.2f) * (5.0f * fl * (1.0f - p.wreckTimer / 40.0f));
            F.lightSources.push_back(L);
        }
    }
    // bombs in flight
    for (const Bomb& b : bombs_) {
        if (b.plane < 0 || b.plane >= (int)planes_.size()) continue;
        const AircraftParts& P = acParts_[planes_[b.plane].type];
        if (P.bomb < 0) continue;
        Vec3 dv = length(b.v) > 1 ? normalize(b.v) : Vec3(0, -1, 0);
        // orient +z along the velocity
        Vec3 ax = cross(Vec3(0, 0, 1), dv);
        float s = length(ax);
        Quat q = s > 1e-4f ? Quat::axisAngle(ax / s, std::atan2(s, dv.z)) : (dv.z > 0 ? Quat() : Quat::axisAngle(Vec3(1, 0, 0), kPi));
        MeshDraw md;
        md.mesh = (b.customMesh >= 0) ? b.customMesh : P.bomb;
        md.model = Mat4::translation(b.p) * Mat4::rotation(q);
        F.meshes.push_back(md);
    }
    // live AIM-9M Sidewinder missiles in flight (sleek 3D mesh oriented along velocity!)
    for (const Aim9Missile& m : missiles_) {
        if (m.plane < 0 || m.plane >= (int)planes_.size()) continue;
        const AircraftParts& P = acParts_[planes_[m.plane].type];
        if (P.aim9 < 0) continue;
        Vec3 dv = length(m.v) > 1.0f ? normalize(m.v) : Vec3(0, 0, 1);
        Vec3 ax = cross(Vec3(0, 0, 1), dv);
        float sl = length(ax);
        Quat q = sl > 1e-4f ? Quat::axisAngle(ax / sl, std::atan2(sl, dv.z)) : (dv.z > 0 ? Quat() : Quat::axisAngle(Vec3(1, 0, 0), kPi));
        MeshDraw md;
        md.mesh = P.aim9;
        md.model = Mat4::translation(m.p) * Mat4::rotation(q);
        F.meshes.push_back(md);
    }

    // ---- Realistic 3D ICAO/FAA Airport Runway Lighting Fixtures ----
    if (!acParts_.empty() && acParts_[0].navLight >= 0 && sim_) {
        static const MeshBank* sRwyBank = nullptr;
        static int sEdgePostMesh = -1;
        static int sInsetMesh    = -1;
        static int sPapiBoxMesh  = -1;
        static int sPapiLensMesh = -1;
        static int sAlsMastMesh  = -1;
        if (sRwyBank != &meshBank_) {
            sRwyBank = &meshBank_;
            auto packCol = [](float r, float g, float b, float gl = 0.35f) -> uint32_t {
                auto c = [](float v) -> uint32_t { return (uint32_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); };
                return c(r) | (c(g) << 8) | (c(b) << 16) | (c(gl) << 24);
            };
            auto addBox = [](SmoothMesh& m, Vec3 ctr, Vec3 sz, uint32_t col) {
                Vec3 h = sz * 0.5f;
                struct F { Vec3 n; Vec3 v[4]; };
                F faces[6] = {
                    {{ 1,0,0}, {{ h.x,-h.y,-h.z},{ h.x, h.y,-h.z},{ h.x, h.y, h.z},{ h.x,-h.y, h.z}}},
                    {{-1,0,0}, {{-h.x,-h.y, h.z},{-h.x, h.y, h.z},{-h.x, h.y,-h.z},{-h.x,-h.y,-h.z}}},
                    {{0, 1,0}, {{-h.x, h.y,-h.z},{-h.x, h.y, h.z},{ h.x, h.y, h.z},{ h.x, h.y,-h.z}}},
                    {{0,-1,0}, {{-h.x,-h.y, h.z},{-h.x,-h.y,-h.z},{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z}}},
                    {{0,0, 1}, {{-h.x,-h.y, h.z},{ h.x,-h.y, h.z},{ h.x, h.y, h.z},{-h.x, h.y, h.z}}},
                    {{0,0,-1}, {{ h.x,-h.y,-h.z},{-h.x,-h.y,-h.z},{-h.x, h.y,-h.z},{ h.x, h.y,-h.z}}},
                };
                for (const auto& f : faces) {
                    uint32_t base = (uint32_t)m.v.size();
                    for (int k = 0; k < 4; ++k) {
                        Vec3 pt = ctr + f.v[k];
                        m.v.push_back({pt.x, pt.y, pt.z, f.n.x, f.n.y, f.n.z, col});
                    }
                    m.idx.push_back(base+0); m.idx.push_back(base+1); m.idx.push_back(base+2);
                    m.idx.push_back(base+0); m.idx.push_back(base+2); m.idx.push_back(base+3);
                }
            };
            uint32_t darkSteel = packCol(0.14f, 0.15f, 0.17f, 0.55f);
            uint32_t galvSteel = packCol(0.46f, 0.48f, 0.50f, 0.50f);
            uint32_t avYellow  = packCol(0.92f, 0.72f, 0.08f, 0.40f);
            uint32_t hoodBlack = packCol(0.08f, 0.09f, 0.10f, 0.30f);
            uint32_t concrete  = packCol(0.42f, 0.42f, 0.40f, 0.15f);

            // 1. Elevated Runway Edge / Threshold / End Light Stand (bolted steel base + yellow frangible post + lamp head)
            {
                SmoothMesh m; m.name = "rwy_edge_post";
                addBox(m, {0, 0.025f, 0}, {0.36f, 0.05f, 0.36f}, darkSteel);
                addBox(m, {0, 0.22f,  0}, {0.065f, 0.36f, 0.065f}, avYellow);
                addBox(m, {0, 0.41f,  0}, {0.15f, 0.09f, 0.15f}, hoodBlack);
                sEdgePostMesh = meshBank_.add(std::move(m));
            }
            // 2. Flush In-Pavement Centerline / Threshold Light Housing
            {
                SmoothMesh m; m.name = "rwy_inset_housing";
                addBox(m, {0, 0.018f, 0}, {0.30f, 0.036f, 0.30f}, darkSteel);
                addBox(m, {0, 0.038f, 0}, {0.18f, 0.018f, 0.18f}, hoodBlack);
                sInsetMesh = meshBank_.add(std::move(m));
            }
            // 3. Real PAPI Optical Light Box on Twin Steel Legs (facing -Z approach direction)
            {
                SmoothMesh m; m.name = "rwy_papi_box";
                addBox(m, {-0.38f, 0.03f, 0}, {0.26f, 0.06f, 0.26f}, concrete);
                addBox(m, { 0.38f, 0.03f, 0}, {0.26f, 0.06f, 0.26f}, concrete);
                addBox(m, {-0.38f, 0.32f, 0}, {0.07f, 0.56f, 0.07f}, darkSteel);
                addBox(m, { 0.38f, 0.32f, 0}, {0.07f, 0.56f, 0.07f}, darkSteel);
                addBox(m, { 0.00f, 0.72f, 0.03f}, {1.12f, 0.42f, 0.56f}, avYellow);
                addBox(m, { 0.00f, 0.92f,-0.28f}, {1.14f, 0.05f, 0.18f}, hoodBlack);
                addBox(m, { 0.00f, 0.72f,-0.24f}, {0.96f, 0.28f, 0.05f}, hoodBlack);
                sPapiBoxMesh = meshBank_.add(std::move(m));
            }
            // 4. PAPI Rectangular Optical Lens Strip
            {
                SmoothMesh m; m.name = "rwy_papi_lens";
                addBox(m, {0, 0.72f, -0.27f}, {0.72f, 0.16f, 0.04f}, packCol(1, 1, 1, 1.0f));
                sPapiLensMesh = meshBank_.add(std::move(m));
            }
            // 5. ALS Approach Light Steel Mast + Horizontal Crossbar
            {
                SmoothMesh m; m.name = "rwy_als_mast";
                addBox(m, {0, 0.06f, 0}, {0.42f, 0.12f, 0.42f}, concrete);
                addBox(m, {0, 0.48f, 0}, {0.09f, 0.80f, 0.09f}, galvSteel);
                addBox(m, {0, 0.84f, 0}, {4.90f, 0.08f, 0.09f}, galvSteel);
                for (int b = -1; b <= 1; ++b) {
                    addBox(m, {(float)b * 2.2f, 0.91f, 0}, {0.14f, 0.09f, 0.14f}, hoodBlack);
                }
                sAlsMastMesh = meshBank_.add(std::move(m));
            }

        }

        const auto* pStart = sim_->data().findPoi("runway_start");
        const auto* pEnd   = sim_->data().findPoi("runway_end");
        if (pStart && pEnd) {
            Vec3 rStart(pStart->x, pStart->y, pStart->z);
            Vec3 rEnd(pEnd->x, pEnd->y, pEnd->z);
            Vec3 rDelta = rEnd - rStart;
            float rLen  = length(rDelta);
            if (rLen > 200.0f) {
                const int bulbMesh = acParts_[0].navLight;
                const Vec3 rFwd    = rDelta / rLen;
                const Vec3 rRight  = normalize(cross(rFwd, Vec3(0, 1, 0)));
                const float rYaw   = std::atan2(rFwd.x, rFwd.z);
                const Mat4  rRot   = Mat4::rotationY(rYaw);
                const float rHalfW = 23.5f;
                const float boost  = 1.0f + night * 1.8f;

                auto drawFixture = [&](int meshId, const Vec3& basePos, const Mat4& rotM, float maxDist) {
                    if (meshId < 0) return;
                    if (length(basePos - camPos_) > maxDist) return;
                    MeshDraw md;
                    md.mesh  = meshId;
                    md.model = Mat4::translation(basePos) * rotM;
                    md.tint  = Vec3(1, 1, 1);
                    F.meshes.push_back(md);
                };

                // True physical bulb size up close (< 200 m -> zero magic floating orbs!),
                // gently blooming only at long approach distances (200 m .. 5 km) for night/fog visibility.
                auto emitLens = [&](const Vec3& pos, const Vec3& col, float physSz, float em,
                                    bool pool = false, float poolRad = 26.0f, float poolGain = 1.4f) {
                    float dist = length(pos - camPos_);
                    if (dist > 6000.0f) return;
                    float farBloom = (dist > 200.0f) ? std::clamp((dist - 200.0f) * 0.0014f, 0.0f, 1.9f) : 0.0f;
                    float sz = physSz + farBloom;
                    MeshDraw md;
                    md.mesh     = bulbMesh;
                    md.model    = Mat4::translation(pos) * Mat4::scale(Vec3(sz));
                    md.tint     = col;
                    md.emissive = em * boost;
                    md.alpha    = 1.0f;
                    F.meshes.push_back(md);
                    if (pool && night > 0.12f && dist < 850.0f) {
                        LightSource L;
                        L.p      = pos + Vec3(0, 0.9f, 0);
                        L.radius = poolRad;
                        L.color  = col * (poolGain * (0.4f + 0.6f * night));
                        F.lightSources.push_back(L);
                    }
                };

                const Vec3 colWhite(1.0f, 0.95f, 0.82f);
                const Vec3 colAmber(1.0f, 0.70f, 0.08f);
                const Vec3 colGreen(0.10f, 1.0f, 0.28f);
                const Vec3 colRed(1.0f, 0.12f, 0.08f);
                const Vec3 colPureW(1.0f, 1.0f, 1.0f);

                // 1. Runway Edge Lights (physical yellow stand + recessed glass dome every 30 m)
                int edgeCount = (int)(rLen / 30.0f);
                for (int i = 0; i <= edgeCount; ++i) {
                    float dAlong = std::min(rLen, (float)i * 30.0f);
                    float frac   = dAlong / rLen;
                    Vec3  col    = (frac >= 0.75f) ? colAmber : colWhite;
                    bool  pool   = (i % 4 == 0);
                    Vec3  cBase  = rStart + rFwd * dAlong;
                    for (int side : {-1, 1}) {
                        Vec3 bp = cBase + rRight * ((float)side * rHalfW);
                        drawFixture(sEdgePostMesh, bp, rRot, 650.0f);
                        emitLens(bp + Vec3(0, 0.48f, 0), col, 0.075f, 15.0f, pool, 28.0f, 1.3f);
                    }
                }

                // 2. Green Threshold Bar (runway_start) + Red End Bar (runway_end)
                for (int k = -5; k <= 5; ++k) {
                    float lat = (float)k * (rHalfW * 0.19f);
                    Vec3 tp = rStart + rRight * lat;
                    Vec3 ep = rEnd   + rRight * lat;
                    drawFixture(sInsetMesh, tp, rRot, 550.0f);
                    drawFixture(sInsetMesh, ep, rRot, 550.0f);
                    emitLens(tp + Vec3(0, 0.065f, 0), colGreen, 0.065f, 20.0f, k == 0, 34.0f, 2.0f);
                    emitLens(ep + Vec3(0, 0.065f, 0), colRed,   0.065f, 20.0f, k == 0, 34.0f, 2.0f);
                }
                // Elevated Green Threshold Wingbars (outside edges)
                for (int side : {-1, 1}) {
                    for (int w = 1; w <= 3; ++w) {
                        float lat = (float)side * (rHalfW + 3.0f + (float)w * 3.0f);
                        Vec3 wp = rStart + rRight * lat;
                        drawFixture(sEdgePostMesh, wp, rRot, 650.0f);
                        emitLens(wp + Vec3(0, 0.48f, 0), colGreen, 0.08f, 22.0f);
                    }
                }

                // 3. Flush In-Pavement Runway Centerline Lights (every 45 m)
                int clCount = (int)(rLen / 45.0f);
                for (int i = 1; i < clCount; ++i) {
                    float dAlong = (float)i * 45.0f;
                    float frac   = dAlong / rLen;
                    Vec3 col = colPureW;
                    if (frac >= 0.90f) col = colRed;
                    else if (frac >= 0.75f && (i & 1)) col = colRed;
                    Vec3 cp = rStart + rFwd * dAlong;
                    drawFixture(sInsetMesh, cp, rRot, 450.0f);
                    emitLens(cp + Vec3(0, 0.055f, 0), col, 0.055f, 11.0f);
                }

                // 4. ALS Approach Lighting System on Galvanized Steel Gantry Masts + Sequenced "Rabbit" Strobe
                const int alsSteps = 7;
                float rabbitPhase = std::fmod((float)time_ * 2.0f, 1.0f);
                int   rabbitIdx   = alsSteps - 1 - std::clamp((int)(rabbitPhase * alsSteps), 0, alsSteps - 1);
                for (int sIdx = 1; sIdx <= alsSteps; ++sIdx) {
                    float dBack = (float)sIdx * 30.0f;
                    Vec3 baseP = rStart - rFwd * dBack;
                    baseP.y = sim_->terrain().height(baseP.x, baseP.z);
                    drawFixture(sAlsMastMesh, baseP, rRot, 900.0f);
                    for (int b = -1; b <= 1; ++b) {
                        emitLens(baseP + rRight * ((float)b * 2.2f) + Vec3(0, 0.98f, 0), colWhite, 0.085f, 16.0f);
                    }
                    if (sIdx == 4) {
                        for (int b = -4; b <= 4; ++b) {
                            if (std::abs(b) <= 1) continue;
                            Vec3 bp = baseP + rRight * ((float)b * 3.2f);
                            drawFixture(sEdgePostMesh, bp, rRot, 750.0f);
                            emitLens(bp + Vec3(0, 0.48f, 0), colWhite, 0.085f, 18.0f);
                        }
                    }
                    if (sIdx - 1 == rabbitIdx) {
                        emitLens(baseP + Vec3(0, 1.05f, 0), colPureW, 0.13f, 42.0f, true, 52.0f, 3.6f);
                    }
                }

                // 5. Real 4-Unit PAPI Optical Light Boxes (left of touchdown zone, 3.0 deg glide slope)
                Vec3 papiAim = rStart + rFwd * 140.0f - rRight * (rHalfW + 10.5f);
                papiAim.y = sim_->terrain().height(papiAim.x, papiAim.z);
                Vec3 toCam   = camPos_ - (papiAim + Vec3(0, 0.72f, 0));
                float hDist  = std::max(1.0f, std::sqrt(toCam.x * toCam.x + toCam.z * toCam.z));
                float gsDeg  = std::atan2(toCam.y, hDist) * (180.0f / kPi);
                const float papiThresh[4] = {2.50f, 2.83f, 3.17f, 3.50f};
                for (int k = 0; k < 4; ++k) {
                    bool isWhite = (gsDeg > papiThresh[k]);
                    Vec3 pPos = papiAim - rRight * ((float)k * 4.2f);
                    pPos.y = sim_->terrain().height(pPos.x, pPos.z);
                    Vec3 pCol = isWhite ? colPureW : colRed;
                    drawFixture(sPapiBoxMesh, pPos, rRot, 1100.0f);
                    float dist = length(pPos - camPos_);
                    if (dist < 6000.0f) {
                        if (dist < 1100.0f && sPapiLensMesh >= 0) {
                            MeshDraw md;
                            md.mesh     = sPapiLensMesh;
                            md.model    = Mat4::translation(pPos) * rRot;
                            md.tint     = pCol;
                            md.emissive = 24.0f * boost;
                            F.meshes.push_back(md);
                        } else {
                            emitLens(pPos + Vec3(0, 0.72f, 0), pCol, 0.12f, 26.0f);
                        }
                        if (k == 1 && night > 0.12f && dist < 850.0f) {
                            LightSource L;
                            L.p      = pPos + Vec3(0, 1.0f, 0);
                            L.radius = 22.0f;
                            L.color  = pCol * (1.6f * (0.4f + 0.6f * night));
                            F.lightSources.push_back(L);
                        }
                    }
                }

                // 6. Night lighting for the 100% destructible voxel B-52H Strategic Bomber Hangar
                Vec3 hCtr;
                float hYaw = 0.0f;
                if (computeB52HangarPose(sim_->data(), sim_->terrain(), hCtr, hYaw)) {
                    float hDist = length(hCtr - camPos_);
                    if (hDist < 5500.0f) {
                        // 4 Red aviation obstruction lights on roof corners
                        const Vec3 corners[4] = {{-35.0f, 20.1f, -30.0f}, {35.0f, 20.1f, -30.0f},
                                                 {-35.0f, 20.1f,  30.0f}, {35.0f, 20.1f,  30.0f}};
                        Quat hq = Quat::axisAngle(Vec3(0, 1, 0), hYaw);
                        for (int ci = 0; ci < 4; ++ci) {
                            Vec3 wp = hCtr + hq.rotate(corners[ci]);
                            emitLens(wp, colRed, 0.14f, 18.0f);
                        }
                        // Interior overhead warm hangar floodlights at night/dusk
                        if (night > 0.12f && hDist < 900.0f) {
                            const Vec3 lamps[4] = {{-16.0f, 16.5f, -12.0f}, {16.0f, 16.5f, -12.0f},
                                                   {-16.0f, 16.5f,  14.0f}, {16.0f, 16.5f,  14.0f}};
                            for (int li = 0; li < 4; ++li) {
                                Vec3 wp = hCtr + hq.rotate(lamps[li]);
                                LightSource L;
                                L.p      = wp;
                                L.radius = 48.0f;
                                L.color  = Vec3(1.0f, 0.90f, 0.72f) * (3.2f * (0.35f + 0.65f * night));
                                F.lightSources.push_back(L);
                            }
                        }
                    }
                }
            }
        }
    }
}
void Game::aircraftAudio(float dt) {
    for (size_t i = 0; i < planes_.size(); ++i) {
        Plane& p = planes_[i];
        const AircraftDef& d = acDefs_[p.type];
        float dist = length(p.fm.pos - camPos_);
        bool piston = !d.engines.empty() && d.engines[0].type == Engine::Type::Piston;
        float run = piston ? std::clamp(p.fm.rpm / std::max(1.0f, d.engines[0].rpmMax), 0.0f, 1.2f) : std::clamp((p.fm.spool - 0.02f) / 0.98f, 0.0f, 1.0f);
        bool audible = !p.wreck && !d.engines.empty() && run > 0.03f && dist < 2500.0f;
        if (!audible) {
            for (uint32_t* v : {&p.engineVoice, &p.abVoice, &p.airVoice})
                if (*v) { audio_->stopVoice(*v, 0.3f); *v = 0; }
            continue;
        }
        float thr = std::clamp(p.in.throttle, 0.0f, 1.1f);
        float vol = (piston ? 0.35f + 0.65f * thr : 0.4f + 0.6f * run) * std::min(1.0f, run * 3.0f) * (d.engines.size() > 2 ? 1.4f : 1.0f);
        float pitch = piston ? 0.35f + 0.75f * run : 0.45f + 0.75f * run;
        if (!p.engineVoice) p.engineVoice = audio_->loop(piston ? SND_PROP_LOOP : SND_JET_LOOP, p.fm.pos, 0.0f, true, SndCat::Effects, 18.0f);
        audio_->setVoice(p.engineVoice, p.fm.pos, vol, pitch);
        float ab = std::clamp((thr - 1.0f) / 0.1f, 0.0f, 1.0f) * p.fm.spool;
        bool hasAb = !piston && !d.engines.empty() && d.engines[0].thrustAB > 0;
        if (hasAb && ab > 0.02f) {
            if (!p.abVoice) p.abVoice = audio_->loop(SND_AB_LOOP, p.fm.pos, 0.0f, true, SndCat::Effects, 25.0f);
            audio_->setVoice(p.abVoice, p.fm.pos, 1.1f * ab, 0.9f);
        } else if (p.abVoice) { audio_->stopVoice(p.abVoice, 0.4f); p.abVoice = 0; }
        // wind over the airframe for the pilot
        if ((int)i == myPlane_) {
            float w = std::clamp(p.fm.tas() / 220.0f, 0.0f, 1.2f);
            if (!p.airVoice) p.airVoice = audio_->loop(SND_AIRFLOW_LOOP, p.fm.pos, 0.0f, false, SndCat::Effects);
            audio_->setVoice(p.airVoice, p.fm.pos, w * w * (airCam_ == 1 ? 0.6f : 0.9f), 0.7f + 0.5f * w);
        } else if (p.airVoice) { audio_->stopVoice(p.airVoice, 0.3f); p.airVoice = 0; }
    }
    // Update F-16 Avionics (Radar Sweep, Betty Voice Warnings, RWR Pings)
    if (myPlane_ >= 0 && myPlane_ < (int)planes_.size()) {
        const Plane& mp = planes_[myPlane_];
        const AircraftDef& md = acDefs_[mp.type];
        const FlightModel& fm = mp.fm;
        bool isJet = !md.engines.empty() && md.engines[0].type != Engine::Type::Piston;

        // Radar sweep oscillation [-60 deg .. +60 deg] at ~110 deg/s
        av_.radarSweep += av_.radarSweepDir * 1.92f * dt;
        const float maxAz = 60.0f * kDeg2Rad;
        if (av_.radarSweep > maxAz) { av_.radarSweep = maxAz; av_.radarSweepDir = -1.0f; }
        if (av_.radarSweep < -maxAz) { av_.radarSweep = -maxAz; av_.radarSweepDir = 1.0f; }

        auto tickCd = [&](float& c) { if (c > 0.0f) c = std::max(0.0f, c - dt); };
        tickCd(av_.bettyGap);
        tickCd(av_.cdPullUp); tickCd(av_.cdOverG); tickCd(av_.cdAoa);
        tickCd(av_.cdMaxSpd); tickCd(av_.cdMinSpd); tickCd(av_.cdBingo);
        tickCd(av_.cdGear);   tickCd(av_.cdStall);  tickCd(av_.cdRwrPing);
        tickCd(av_.flareCd);  tickCd(av_.aim9Cd);   tickCd(av_.sonicBoomCd);

        // AIM-9M Sidewinder IR Seeker Acquisition & Authentic Growl / Lock Tone (single exclusive voice, zero overlap)
        av_.aim9Target = -1;
        if (isJet && !mp.wreck && av_.seekerOn && av_.aim9Left > 0) {
            float bestAng = 14.0f * kDeg2Rad;
            Vec3 nose = fm.forward();
            for (size_t k = 0; k < planes_.size(); ++k) {
                if ((int)k == myPlane_ || planes_[k].wreck) continue;
                Vec3 rel = planes_[k].fm.pos - fm.pos;
                float dist = length(rel);
                if (dist < 40.0f || dist > 7500.0f) continue;
                float ang = std::acos(std::clamp(dot(nose, rel / dist), -1.0f, 1.0f));
                if (ang < bestAng) { bestAng = ang; av_.aim9Target = (int)k; }
            }
            bool locked = (av_.aim9Target >= 0);
            if (!av_.seekerVoice || locked != av_.seekerLockedTone) {
                if (av_.seekerVoice) audio_->stopVoice(av_.seekerVoice, 0.03f);
                av_.seekerVoice = audio_->loop(locked ? SND_AIM9_LOCK : SND_AIM9_GROWL, fm.pos, locked ? 0.55f : 0.42f, false, SndCat::UI);
                av_.seekerLockedTone = locked;
            }
        } else if (av_.seekerVoice) {
            audio_->stopVoice(av_.seekerVoice, 0.06f);
            av_.seekerVoice = 0;
            av_.seekerLockedTone = false;
        }

        if (isJet && !mp.wreck) {
            auto sayBetty = [&](Snd s, float& itemCd, float repeatCooldown, float gapSec = 1.35f) {
                if (av_.bettyGap > 0.0f || itemCd > 0.0f) return false;
                audio_->play2D(s, 0.92f, 1.0f, SndCat::UI);
                itemCd = repeatCooldown;
                av_.bettyGap = gapSec;
                return true;
            };

            GroundFn ground = [this, &fm](float x, float z) { return aircraftGround(x, z, fm.pos.y + 4.0f); };
            float ralt = fm.wheelHeight(ground);
            float tti = fm.vsi() < -2.0f ? ralt / -fm.vsi() : 1e9f;
            float stallA = md.fbw ? md.fbwAlphaMax * kDeg2Rad : Pilot::stallAlpha(md);
            float iasKmh = fm.ias() * 3.6f;

            // Priority-ordered authentic F-16 Betty voice alerts (zero overlap, clean cooldowns)
            if (!fm.onGround() && tti < 3.8f && ralt < 320.0f && ralt > 4.0f && fm.gear < 0.5f) {
                sayBetty(SND_BETTY_PULL_UP, av_.cdPullUp, 2.4f, 1.0f);
            } else if (fm.gLoad > md.gLimit * 0.96f || fm.gLoad < md.gLimitNeg * 0.96f) {
                sayBetty(SND_BETTY_OVER_G, av_.cdOverG, 3.2f, 1.2f);
            } else if (!fm.onGround() && fm.alpha > stallA * 0.94f && fm.ias() > 22.0f) {
                if (!sayBetty(SND_BETTY_AOA_OVER, av_.cdAoa, 3.6f, 1.4f)) {
                    sayBetty(SND_BETTY_STALL_HORN, av_.cdStall, 2.5f, 1.0f);
                }
            } else if (iasKmh > md.vne * 0.96f) {
                sayBetty(SND_BETTY_MAX_SPEED, av_.cdMaxSpd, 4.0f, 1.4f);
            } else if (!fm.onGround() && ralt > 45.0f && iasKmh < 205.0f && fm.gear < 0.5f) {
                sayBetty(SND_BETTY_MIN_SPEED, av_.cdMinSpd, 5.0f, 1.5f);
            } else if (fm.fuel > 0.0f && fm.fuel < md.fuelMax * 0.14f) {
                sayBetty(SND_BETTY_BINGO_FUEL, av_.cdBingo, 16.0f, 1.5f);
            }

            // Gear transition callout
            bool gearDown = (fm.gear > 0.5f);
            if (!av_.gearInit) { av_.gearInit = true; av_.lastGearDown = gearDown; }
            else if (gearDown != av_.lastGearDown) {
                av_.lastGearDown = gearDown;
                if (av_.cdGear <= 0.0f) {
                    audio_->play2D(gearDown ? SND_BETTY_GEAR_DOWN : SND_BETTY_GEAR_UP, 0.80f, 1.0f, SndCat::UI);
                    av_.cdGear = 2.0f;
                    av_.bettyGap = std::max(av_.bettyGap, 1.1f);
                }
            }

            // RWR new contact ping (other live aircraft within 12 km)
            int rwrNow = 0;
            for (size_t k = 0; k < planes_.size(); ++k) {
                if ((int)k == myPlane_ || planes_[k].wreck) continue;
                if (length(planes_[k].fm.pos - fm.pos) < 12000.0f) ++rwrNow;
            }
            if (rwrNow > av_.lastRwrContacts && av_.cdRwrPing <= 0.0f) {
                audio_->play2D(SND_RWR_SEARCH, 0.55f, 1.0f, SndCat::UI);
                av_.cdRwrPing = 3.5f;
            }
            av_.lastRwrContacts = rwrNow;
        }
    }
}

// -------------------------------------------------------------------- HUD --

bool Game::projectToScreen(const Vec3& world, float& sx, float& sy) const {
    Vec3 f = camFwd_, r = normalize(cross(camFwd_, camUp_)), u = cross(r, f);
    Vec3 d = world - camPos_;
    float z = dot(d, f);
    if (z < 0.1f) return false;
    float W = (float)ui_.width(), H = (float)ui_.height();
    float th = std::tan(flightFovDeg() * kDeg2Rad * 0.5f), aspect = W / std::max(1.0f, H);
    sx = W * 0.5f + dot(d, r) / z / (th * aspect) * W * 0.5f;
    sy = H * 0.5f - dot(d, u) / z / th * H * 0.5f;
    return sx > -W && sx < 2 * W && sy > -H && sy < 2 * H;
}

void Game::drawFlightHud() {
    Ui& u = ui_;
    const float s = (float)u.scale();
    const float W = (float)u.width(), H = (float)u.height();
    Plane& p = planes_[myPlane_];
    const AircraftDef& d = acDefs_[p.type];
    const FlightModel& fm = p.fm;
    const uint32_t hud = col::rgba(120, 255, 140, 235), dim = col::rgba(120, 255, 140, 150);
    char b[160];
    auto mark = [&](float x, float y, float r, uint32_t c) {   // small ring of 8 dots
        for (int k = 0; k < 12; ++k) {
            float a = k * kPi / 6;
            u.rect(std::floor(x + std::cos(a) * r - s * 0.5f), std::floor(y + std::sin(a) * r - s * 0.5f), s, s, c);
        }
    };
    auto line = [&](float x0, float y0, float x1, float y1, uint32_t c, float step) {
        float L = std::hypot(x1 - x0, y1 - y0);
        int n = std::max(1, (int)(L / step));
        for (int k = 0; k <= n; ++k) {
            float t = (float)k / n;
            u.rect(std::floor(x0 + (x1 - x0) * t - s * 0.5f), std::floor(y0 + (y1 - y0) * t - s * 0.5f), s, s, c);
        }
    };
    float sx, sy;
    // boresight (where the nose / guns point) and the mouse-aim circle
    if (projectToScreen(fm.pos + fm.forward() * 1000.0f, sx, sy)) {
        u.rect(sx - 6 * s, sy - s * 0.5f, 4 * s, s, hud);
        u.rect(sx + 2 * s, sy - s * 0.5f, 4 * s, s, hud);
        u.rect(sx - s * 0.5f, sy - 6 * s, s, 4 * s, hud);
    }
    if (settings_.gameplay.flightControl == 0 && projectToScreen(camPos_ + aimDir_ * 1000.0f, sx, sy)) mark(sx, sy, 7 * s, col::alpha(col::White, 0.8f));
    // flight path marker and horizon line
    if (fm.tas() > 15.0f && projectToScreen(fm.pos + normalize(fm.vel) * 1000.0f, sx, sy)) {
        mark(sx, sy, 4 * s, hud);
        u.rect(sx - 9 * s, sy - s * 0.5f, 4 * s, s, hud);
        u.rect(sx + 5 * s, sy - s * 0.5f, 4 * s, s, hud);
        u.rect(sx - s * 0.5f, sy - 8 * s, s, 4 * s, hud);
    }
    {
        Vec3 hf = normalize(Vec3(camFwd_.x, 0, camFwd_.z) + Vec3(1e-4f, 0, 0));
        Vec3 hr = normalize(cross(hf, Vec3(0, 1, 0)));
        float ax, ay, bx2, by2;
        if (projectToScreen(camPos_ + hf * 2000.0f - hr * 900.0f, ax, ay) && projectToScreen(camPos_ + hf * 2000.0f + hr * 900.0f, bx2, by2)) {
            float mx = (ax + bx2) * 0.5f, my = (ay + by2) * 0.5f;
            line(ax, ay, mx - (bx2 - ax) * 0.08f, my - (by2 - ay) * 0.08f, dim, 6 * s);
            line(mx + (bx2 - ax) * 0.08f, my + (by2 - ay) * 0.08f, bx2, by2, dim, 6 * s);
        }
    }
    // War Thunder-style 3D Ground-Projected CCIP Bomb Sight (Circle with X flat on the ground/rooftop!)
    if (p.bombsLeft > 0) {
        bool ok = false;
        Vec3 ip = ccipPoint(p, ok);
        if (ok) {
            float dIp = length(ip - fm.pos);
            float rW = std::clamp(3.0f + dIp * 0.015f, 3.2f, 18.0f);
            uint32_t wtCol = (dIp < 180.0f) ? col::rgba(255, 75, 55, 245) : col::rgba(255, 225, 65, 240);
            uint32_t wtDim = col::alpha(wtCol, 0.55f);
            Vec3 ipLift = ip + Vec3(0, 0.25f, 0);
            const int NSEG = 28;
            float prevX = 0, prevY = 0;
            bool prevOk = false;
            for (int k = 0; k <= NSEG; ++k) {
                float a = (float)k * (2.0f * kPi / (float)NSEG);
                Vec3 wp = ipLift + Vec3(std::cos(a) * rW, 0.0f, std::sin(a) * rW);
                float px, py;
                bool pOk = projectToScreen(wp, px, py);
                if (pOk && prevOk) line(prevX, prevY, px, py, wtCol, std::max(1.5f, 2.0f * s));
                prevX = px; prevY = py; prevOk = pOk;
            }
            float xr = rW * 0.82f;
            float x1, y1, x2, y2;
            if (projectToScreen(ipLift + Vec3(-xr, 0, -xr), x1, y1) && projectToScreen(ipLift + Vec3(xr, 0, xr), x2, y2))
                line(x1, y1, x2, y2, wtCol, std::max(1.5f, 2.0f * s));
            if (projectToScreen(ipLift + Vec3(-xr, 0,  xr), x1, y1) && projectToScreen(ipLift + Vec3(xr, 0, -xr), x2, y2))
                line(x1, y1, x2, y2, wtCol, std::max(1.5f, 2.0f * s));
            if (projectToScreen(ipLift, sx, sy)) {
                u.rect(sx - 2 * s, sy - 2 * s, 4 * s, 4 * s, wtCol);
                float fx, fy;
                if (projectToScreen(fm.pos + fm.forward() * 500.0f, fx, fy)) line(fx, fy, sx, sy, wtDim, 10 * s);
            }
        }
    }
    // =========================================================================
    // War Thunder Modern Jet HUD (Top-Left Telemetry, Heading Tape, Warnings,
    // AN/APG-66/68 Top-Right Radar, AN/ALR-56M Left Circular RWR)
    // =========================================================================
    int ts = (int)s;
    int sm = std::max(1, ts - 1);
    bool piston = !d.engines.empty() && d.engines[0].type == Engine::Type::Piston;
    GroundFn ground = [this, &fm](float x, float z) { return aircraftGround(x, z, fm.pos.y + 4.0f); };
    float ralt = std::max(0.0f, fm.wheelHeight(ground));
    const uint32_t wtBg    = col::rgba(10, 14, 18, 138);
    const uint32_t wtLine  = col::rgba(110, 235, 135, 110);
    const uint32_t wtAmber = col::rgba(255, 185, 55, 245);
    const uint32_t wtRed   = col::rgba(255, 72, 62, 250);
    const uint32_t wtLabel = col::rgba(165, 215, 175, 185);
    const uint32_t wtVal   = col::rgba(235, 255, 240, 245);

    // 1. Top-Left War Thunder Telemetry Block
    {
        float x0 = 12 * s, y0 = 12 * s;
        float bw = 136 * s, bh = 104 * s;
        u.rect(x0, y0, bw, bh, wtBg);
        u.rect(x0, y0, 2 * s, bh, p.throttle > 1.0f ? wtRed : hud);
        float rx = x0 + 7 * s, ry = y0 + 5 * s, rowH = 10.5f * s;

        // THR / WEP / AB
        bool abOn = p.throttle > 1.0f;
        const char* boostLbl = piston ? "WEP" : "WEP";
        if (abOn) std::snprintf(b, sizeof(b), "%s", boostLbl);
        else      std::snprintf(b, sizeof(b), "%3.0f%%", std::clamp(p.throttle, 0.0f, 1.0f) * 100.0f);
        u.text(rx, ry, "THR", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, abOn ? wtRed : hud, ts, true);
        ry += rowH;

        // IAS km/h
        float iasKmh = fm.ias() * 3.6f;
        std::snprintf(b, sizeof(b), "%4.0f km/h", iasKmh);
        u.text(rx, ry, "IAS", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, iasKmh > d.vne * 0.94f ? wtRed : wtVal, ts, true);
        ry += rowH;

        // MACH (jets) or TAS (piston)
        if (!piston) {
            std::snprintf(b, sizeof(b), "%.2f", fm.mach());
            u.text(rx, ry, "MACH", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, fm.mach() > 1.0f ? wtAmber : wtVal, sm, true);
        } else {
            std::snprintf(b, sizeof(b), "%.0f km/h", fm.tas() * 3.6f);
            u.text(rx, ry, "TAS", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, wtVal, sm, true);
        }
        ry += rowH;

        // ALT m + RALT
        std::snprintf(b, sizeof(b), "%4.0f m", fm.pos.y);
        u.text(rx, ry, "ALT", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, wtVal, ts, true);
        ry += rowH;

        if (ralt < 800.0f) {
            std::snprintf(b, sizeof(b), "%4.0f m", ralt);
            u.text(rx, ry, "RALT", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, ralt < 45.0f ? wtAmber : dim, sm, true);
            ry += rowH;
        } else {
            std::snprintf(b, sizeof(b), "%+.0f m/s", fm.vsi());
            u.text(rx, ry, "VSI", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, dim, sm, true);
            ry += rowH;
        }

        // G-LOAD + AOA
        uint32_t gCol = (fm.gLoad > d.gLimit * 0.88f || fm.gLoad < d.gLimitNeg * 0.88f) ? wtRed
                      : (fm.gLoad > d.gLimit * 0.65f ? wtAmber : wtVal);
        std::snprintf(b, sizeof(b), "%+.1fG   %.0f", fm.gLoad, fm.alpha / kDeg2Rad);
        u.text(rx, ry, "G/AOA", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, gCol, sm, true);
        ry += rowH;

        // FUEL
        int fuelPct = (int)std::lround(std::clamp(fm.fuel / std::max(1.0f, d.fuelMax), 0.0f, 1.0f) * 100.0f);
        std::snprintf(b, sizeof(b), "%d%% (%.0f kg)", fuelPct, fm.fuel);
        u.text(rx, ry, "FUEL", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, fuelPct < 15 ? wtRed : dim, sm, true);
        ry += rowH;

        // AMMO / WEAPONS
        int ammo = 0;
        for (int a : p.ammo) ammo += a;
        if (p.gunReloadTimer > 0.0f) {
            std::snprintf(b, sizeof(b), "RLD %.1fs  B:%d", p.gunReloadTimer, p.bombsLeft);
            u.text(rx, ry, "WPN", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, wtAmber, sm, true);
        } else {
            if (!piston) {
                std::snprintf(b, sizeof(b), "%s  M:%d B:%d [U]", av_.secWeapon == 0 ? "AIM-9M" : "GBU-12", av_.aim9Left, p.bombsLeft);
            } else {
                std::snprintf(b, sizeof(b), "%d  BMB:%d", ammo, p.bombsLeft);
            }
            u.text(rx, ry, "WPN", wtLabel, sm, false);
            u.text(rx + 42 * s, ry, b, hud, sm, true);
        }
        ry += rowH;

        // Configuration strip (GEAR / FLAP / AIRBRAKE)
        static const char* fl[] = {"UP", "T/O", "LDG"};
        if (!piston) {
            std::snprintf(b, sizeof(b), "FLR:%d %s%s", av_.flaresLeft,
                          fm.gear > 0.5f ? "GEAR " : "", p.airbrake ? "BRK" : "");
        } else {
            std::snprintf(b, sizeof(b), "G:%s F:%s%s",
                          fm.gear > 0.98f ? "DN" : fm.gear < 0.02f ? "UP" : "..",
                          fl[p.flapStep], p.airbrake ? " BRK" : "");
        }
        u.text(rx, ry, "CMDS", wtLabel, sm, false);
        u.text(rx + 42 * s, ry, b, (p.airbrake || fm.gear > 0.5f) ? wtAmber : dim, sm, true);
    }

    // 2. Top-Center War Thunder Heading Tape
    {
        float hdg = fm.heading();
        float cx = W * 0.5f, ty = 12 * s;
        u.rect(cx - 94 * s, ty - 2 * s, 188 * s, 19 * s, wtBg);
        u.rect(cx - 94 * s, ty + 16 * s, 188 * s, std::max(1.0f, s * 0.5f), wtLine);
        for (int k = -30; k <= 30; k += 5) {
            float hh = std::floor((hdg + k) / 5.0f) * 5.0f;
            float off = hh - hdg;
            float x = cx + off * 2.9f * s;
            if (x < cx - 90 * s || x > cx + 90 * s) continue;
            int hv = ((int)std::lround(hh) % 360 + 360) % 360;
            bool major = hv % 30 == 0;
            u.rect(x, ty, s, major ? 5 * s : 3 * s, hud);
            if (major) {
                const char* nm = hv == 0 ? "N" : hv == 90 ? "E" : hv == 180 ? "S" : hv == 270 ? "W" : nullptr;
                std::snprintf(b, sizeof(b), "%s", nm ? nm : std::to_string(hv / 10).c_str());
                u.textCentered(x, ty + 6.5f * s, b, hud, sm);
            }
        }
        u.rect(cx - 14 * s, ty + 18 * s, 28 * s, 11 * s, wtBg);
        u.frame(cx - 14 * s, ty + 18 * s, 28 * s, 11 * s, std::max(1.0f, s * 0.5f), wtLine);
        std::snprintf(b, sizeof(b), "%03.0f", hdg);
        u.textCentered(cx, ty + 20 * s, b, wtVal, sm);
    }

    // 3. F-16 AN/APG-66/68 Top-Right Radar Display (War Thunder PPI / B-Scope)
    if (!piston) {
        const float rSize = 96.0f * s;
        const float rx0 = W - rSize - 12 * s;
        const float ry0 = 12 * s;
        const float rcx = rx0 + rSize * 0.5f;
        const float rcy = ry0 + rSize - 8 * s;
        const float radR = rSize * 0.78f;
        const float rangeM = 12000.0f;

        u.rect(rx0, ry0, rSize, rSize + 10 * s, wtBg);
        u.frame(rx0, ry0, rSize, rSize + 10 * s, std::max(1.0f, s * 0.5f), wtLine);
        u.text(rx0 + 4 * s, ry0 + 3 * s, "SRC PD", hud, std::max(1, sm - 1), false);
        u.text(rx0 + rSize - 26 * s, ry0 + 3 * s, "12km", dim, std::max(1, sm - 1), false);

        // +/- 60 deg azimuth sector borders
        const float secA = 60.0f * kDeg2Rad;
        line(rcx, rcy, rcx + std::sin(-secA) * radR, rcy - std::cos(-secA) * radR, wtLine, 3 * s);
        line(rcx, rcy, rcx + std::sin( secA) * radR, rcy - std::cos( secA) * radR, wtLine, 3 * s);
        // 3 concentric range arcs (4 km, 8 km, 12 km)
        for (int ring = 1; ring <= 3; ++ring) {
            float rr = radR * ((float)ring / 3.0f);
            for (int st = -12; st <= 12; ++st) {
                float a = ((float)st / 12.0f) * secA;
                u.rect(rcx + std::sin(a) * rr, rcy - std::cos(a) * rr, s, s, col::alpha(hud, 0.42f));
            }
        }
        // Live animated radar sweep line
        float swX = rcx + std::sin(av_.radarSweep) * radR;
        float swY = rcy - std::cos(av_.radarSweep) * radR;
        line(rcx, rcy, swX, swY, col::rgba(130, 255, 160, 220), 2 * s);

        // Plot live aircraft contacts inside forward +/-60 deg, 12 km cone
        Vec3 fwdH = normalize(Vec3(fm.forward().x, 0.0f, fm.forward().z) + Vec3(1e-4f, 0.0f, 0.0f));
        Vec3 rightH = normalize(cross(fwdH, Vec3(0, 1, 0)));
        for (size_t k = 0; k < planes_.size(); ++k) {
            if ((int)k == myPlane_ || planes_[k].wreck) continue;
            Vec3 rel = planes_[k].fm.pos - fm.pos;
            float dist = std::hypot(rel.x, rel.z);
            if (dist < 10.0f || dist > rangeM) continue;
            float fx = dot(rel, rightH);
            float fz = dot(rel, fwdH);
            float az = std::atan2(fx, fz);
            if (std::fabs(az) > secA) continue;
            float rr = (dist / rangeM) * radR;
            float bx2 = rcx + std::sin(az) * rr;
            float by2 = rcy - std::cos(az) * rr;
            u.rect(bx2 - 2.5f * s, by2 - 1.0f * s, 5.0f * s, 2.0f * s, col::rgba(90, 255, 125, 255));
        }
        // Plot laser-locked ground target on radar if within cone
        if (laserLocked_) {
            Vec3 rel = laserTarget_ - fm.pos;
            float dist = std::hypot(rel.x, rel.z);
            if (dist > 10.0f && dist <= rangeM) {
                float az = std::atan2(dot(rel, rightH), dot(rel, fwdH));
                if (std::fabs(az) <= secA) {
                    float rr = (dist / rangeM) * radR;
                    float bx2 = rcx + std::sin(az) * rr;
                    float by2 = rcy - std::cos(az) * rr;
                    u.frame(bx2 - 2.5f * s, by2 - 2.5f * s, 5.0f * s, 5.0f * s, s, wtAmber);
                }
            }
        }
        u.text(rx0 + 4 * s, ry0 + rSize + 1 * s, "AN/APG-68", col::alpha(hud, 0.70f), std::max(1, sm - 1), false);
    }

    // 4. F-16 AN/ALR-56M Left Circular RWR (Radar Warning Receiver)
    if (!piston) {
        const float rwrR = 38.0f * s;
        const float cx = 16 * s + rwrR;
        const float cy = H * 0.56f;
        // Dark circular scope backdrop
        u.rect(cx - rwrR - 4 * s, cy - rwrR - 12 * s, (rwrR + 4 * s) * 2, (rwrR + 4 * s) * 2 + 10 * s, col::rgba(8, 13, 14, 132));
        u.frame(cx - rwrR - 4 * s, cy - rwrR - 12 * s, (rwrR + 4 * s) * 2, (rwrR + 4 * s) * 2 + 10 * s, std::max(1.0f, s * 0.5f), wtLine);
        u.textCentered(cx, cy - rwrR - 10 * s, "RWR  ALR-56M", hud, std::max(1, sm - 1));
        // Outer & inner rings
        for (int k = 0; k < 36; ++k) {
            float a = (float)k * (2.0f * kPi / 36.0f);
            u.rect(cx + std::cos(a) * rwrR, cy + std::sin(a) * rwrR, s, s, col::alpha(hud, 0.65f));
            if ((k & 1) == 0) u.rect(cx + std::cos(a) * (rwrR * 0.45f), cy + std::sin(a) * (rwrR * 0.45f), s, s, col::alpha(hud, 0.35f));
        }
        // Center aircraft symbol (+)
        u.rect(cx - 4 * s, cy - s * 0.5f, 8 * s, s, hud);
        u.rect(cx - s * 0.5f, cy - 5 * s, s, 10 * s, hud);

        // Directional threat indicators relative to F-16 nose
        Vec3 fwdH = normalize(Vec3(fm.forward().x, 0.0f, fm.forward().z) + Vec3(1e-4f, 0.0f, 0.0f));
        Vec3 rightH = normalize(cross(fwdH, Vec3(0, 1, 0)));
        for (size_t k = 0; k < planes_.size(); ++k) {
            if ((int)k == myPlane_ || planes_[k].wreck) continue;
            Vec3 rel = planes_[k].fm.pos - fm.pos;
            float dist = std::hypot(rel.x, rel.z);
            if (dist < 15.0f || dist > 12000.0f) continue;
            float az = std::atan2(dot(rel, rightH), dot(rel, fwdH));
            float ringF = std::clamp(0.32f + 0.58f * (dist / 12000.0f), 0.32f, 0.88f);
            float tx = cx + std::sin(az) * (rwrR * ringF);
            float ty = cy - std::cos(az) * (rwrR * ringF);
            uint32_t tCol = dist < 2500.0f ? wtAmber : hud;
            line(cx + std::sin(az) * (rwrR * 0.18f), cy - std::cos(az) * (rwrR * 0.18f), tx, ty, col::alpha(tCol, 0.55f), 3 * s);
            u.textCentered(tx, ty - 3 * s, "F", tCol, std::max(1, sm - 1));
        }
    }

    // 5. War Thunder-Style Clean, Non-Intrusive Warning Strip (Bottom-Center, max 2 alerts)
    {
        struct WtWarn { std::string text; uint32_t color; bool urgent; };
        std::vector<WtWarn> w;
        float stallA = d.fbw ? d.fbwAlphaMax * kDeg2Rad : Pilot::stallAlpha(d);
        float tti = fm.vsi() < -1.5f ? ralt / -fm.vsi() : 1e9f;
        if (!fm.onGround() && tti < 4.0f && ralt < 360.0f && fm.gear < 0.5f) w.push_back({"PULL UP", wtRed, true});
        if (fm.gLoad > d.gLimit * 0.96f || fm.gLoad < d.gLimitNeg * 0.96f)    w.push_back({"EXTREME OVERLOAD", wtRed, true});
        if (fm.ias() * 3.6f > d.vne * 0.95f)                                  w.push_back({"REDUCE SPEED", wtRed, true});
        if (!fm.onGround() && fm.alpha > stallA * 0.93f && fm.ias() > 18.0f)  w.push_back({"CRITICAL AOA", wtAmber, true});
        if (!fm.onGround() && fm.gear < 0.5f && ralt < 55.0f && fm.vsi() < -1.5f && fm.ias() < 95.0f) w.push_back({"EXTEND GEAR", wtAmber, false});
        if (!p.engineOn || (!fm.engineRunning && fm.rpm < 1.0f))              w.push_back({"ENGINE OFF  (I)", wtAmber, false});
        if (fm.fuel <= 0.0f)                                                  w.push_back({"NO FUEL", wtRed, true});
        else if (fm.fuel < d.fuelMax * 0.14f)                                 w.push_back({"BINGO FUEL", wtAmber, false});
        if (fm.damageWings + fm.damageTail + fm.damageEngine > 0.35f)         w.push_back({"AIRFRAME DAMAGE", wtAmber, false});

        float pulse = 0.72f + 0.28f * std::sin((float)time_ * 9.0f);
        size_t showN = std::min<size_t>(w.size(), 2);
        for (size_t i = 0; i < showN; ++i) {
            float wy = H * 0.73f + (float)i * (16 * s);
            float tw = u.textWidth(w[i].text, ts) + 18 * s;
            float alphaMul = w[i].urgent ? pulse : 0.95f;
            u.rect(W * 0.5f - tw * 0.5f, wy - 2 * s, tw, 13 * s, col::rgba(12, 12, 14, 155));
            u.rect(W * 0.5f - tw * 0.5f, wy - 2 * s, 2.5f * s, 13 * s, col::alpha(w[i].color, alphaMul));
            u.textCentered(W * 0.5f, wy + 1 * s, w[i].text, col::alpha(w[i].color, alphaMul), ts);
        }
    }

    // 6. AIM-9M Sidewinder IR Seeker Reticle (War Thunder style)
    if (!piston && av_.seekerOn && av_.aim9Left > 0) {
        float scx = W * 0.5f, scy = H * 0.5f;
        if (projectToScreen(fm.pos + fm.forward() * 1000.0f, sx, sy)) { scx = sx; scy = sy; }
        bool locked = (av_.aim9Target >= 0 && av_.aim9Target < (int)planes_.size());
        uint32_t sCol = locked ? wtRed : col::rgba(210, 255, 220, 195);
        float outerR = 34.0f * s;
        for (int k = 0; k < 32; ++k) {
            float a = (float)k * (2.0f * kPi / 32.0f);
            u.rect(scx + std::cos(a) * outerR, scy + std::sin(a) * outerR, s, s, col::alpha(sCol, 0.72f));
        }
        if (locked) {
            float tx, ty;
            if (projectToScreen(planes_[av_.aim9Target].fm.pos, tx, ty)) {
                float lockR = 11.0f * s;
                for (int k = 0; k < 20; ++k) {
                    float a = (float)k * (2.0f * kPi / 20.0f);
                    u.rect(tx + std::cos(a) * lockR, ty + std::sin(a) * lockR, s * 1.2f, s * 1.2f, wtRed);
                }
                u.textCentered(tx, ty - lockR - 10 * s, "LOCK  [SPACE] FIRE", wtRed, sm);
            }
        } else {
            u.textCentered(scx, scy + outerR + 6 * s, "IR SEEKER  [SPACE] FIRE", sCol, std::max(1, sm - 1));
        }
    }

    // 7. War Thunder Bottom-Docked Secondary Weapons Matrix (Key L when parked)
    if (!piston && fm.onGround() && fm.tas() < 14.0f) {
        if (!av_.loadoutOpen) {
            float pw2 = 152 * s;
            u.rect(W * 0.5f - pw2 * 0.5f, H - 28 * s, pw2, 16 * s, wtBg);
            u.frame(W * 0.5f - pw2 * 0.5f, H - 28 * s, pw2, 16 * s, std::max(1.0f, s * 0.5f), wtLine);
            u.textCentered(W * 0.5f, H - 24 * s, "[L] SECONDARY WEAPONS", hud, sm);
        } else {
            // Exact War Thunder layout: dark slate bottom-docked matrix below the front-framed jet!
            float mw = std::min(W * 0.84f, 520 * s);
            float mh = 158 * s;
            float mx = (W - mw) * 0.5f;
            float my = H - mh - 14 * s;
            uint32_t wtPanel = col::rgba(23, 29, 36, 238);
            uint32_t wtRowBg = col::rgba(31, 39, 48, 225);
            uint32_t wtRowSel = col::rgba(46, 60, 74, 242);
            uint32_t wtCell  = col::rgba(28, 35, 43, 235);
            uint32_t wtDiv   = col::rgba(62, 74, 88, 170);

            u.rect(mx, my, mw, mh, wtPanel);
            u.frame(mx, my, mw, mh, std::max(1.0f, s * 0.5f), wtDiv);

            // Column widths matching War Thunder Secondary Weapons table
            float colL = mw * 0.26f;   // Left preset names
            float colC = mw * 0.42f;   // Center pylon matrix grid
            float colR = mw - colL - colC; // Right spec delta sheet
            float xC = mx + colL;
            float xR = xC + colC;
            float bodyH = mh - 24 * s;

            // Vertical column dividers
            u.rect(xC, my, std::max(1.0f, s * 0.5f), bodyH, wtDiv);
            u.rect(xR, my, std::max(1.0f, s * 0.5f), bodyH, wtDiv);

            // Helper to draw crisp War Thunder-style weapon icons inside a matrix cell
            auto drawWeaponIcon = [&](float cx, float cy, float sz, int type, bool active) {
                float r = sz * 0.34f;
                if (type == 1) { // AIM-9M Sidewinder: green IR seeker ring + cross + missile core
                    uint32_t ic = active ? col::rgba(145, 240, 120, 245) : col::rgba(110, 170, 95, 200);
                    u.frame(cx - r, cy - r, r * 2, r * 2, std::max(1.0f, s * 0.6f), ic);
                    u.rect(cx - r * 1.25f, cy - s * 0.4f, r * 2.5f, s * 0.8f, ic);
                    u.rect(cx - s * 0.4f, cy - r * 1.25f, s * 0.8f, r * 2.5f, ic);
                    u.rect(cx - r * 0.35f, cy - r * 0.35f, r * 0.7f, r * 0.7f, wtVal);
                } else if (type == 2) { // GBU-12 Paveway II: amber laser-guided bomb icon
                    uint32_t ic = active ? col::rgba(245, 185, 65, 245) : col::rgba(185, 140, 55, 200);
                    u.frame(cx - r, cy - r, r * 2, r * 2, std::max(1.0f, s * 0.6f), ic);
                    u.rect(cx - r * 0.45f, cy - r * 0.75f, r * 0.9f, r * 1.5f, ic);
                    u.rect(cx - r * 0.8f, cy + r * 0.35f, r * 1.6f, r * 0.35f, wtVal);
                } else if (type == 3) { // CMDS Flares/Chaff pod: teal perforated grid icon
                    uint32_t ic = col::rgba(95, 205, 195, 235);
                    u.rect(cx - r * 1.05f, cy - r * 0.65f, r * 2.1f, r * 1.3f, col::rgba(38, 86, 86, 220));
                    u.frame(cx - r * 1.05f, cy - r * 0.65f, r * 2.1f, r * 1.3f, std::max(1.0f, s * 0.5f), ic);
                    for (int gx = -1; gx <= 1; ++gx)
                        for (int gy = 0; gy < 2; ++gy)
                            u.rect(cx + gx * r * 0.55f - s * 0.6f, cy + (gy ? r * 0.18f : -r * 0.32f), s * 1.2f, s * 1.2f, ic);
                }
            };

            // 5 Preset rows (4 built-in + 1 editable Custom Loadout row at bottom, matching War Thunder!)
            struct WtPreset { const char* name; int slots[4]; };
            static const WtPreset kPre[4] = {
                {"AIM-9M x4",          {1, 1, 1, 1}},
                {"AIM-9M x2, GBU x2",  {1, 2, 2, 1}},
                {"GBU-12 x4",          {2, 2, 2, 2}},
                {"Clean (No Pods)",    {0, 0, 0, 0}},
            };
            float rowH2 = 21 * s;
            float cellW = colC / 5.0f;

            for (int r = 0; r < 5; ++r) {
                float ry2 = my + (r < 4 ? r * rowH2 : (4 * rowH2 + 12 * s));
                if (r == 4) {
                    // Section header "User weapon" just like War Thunder
                    u.rect(mx, my + 4 * rowH2, colL + colC, 12 * s, col::rgba(17, 22, 28, 240));
                    u.textCentered(mx + (colL + colC) * 0.5f, my + 4 * rowH2 + 2.5f * s, "User weapon  (click pylons below to customize)", ident::TextDim, std::max(1, sm - 1));
                }
                bool isSel = (av_.loadoutPreset == r);
                bool rowHov = u.mouseX() >= mx && u.mouseX() < xR && u.mouseY() >= ry2 && u.mouseY() < ry2 + rowH2;
                u.rect(mx + 1, ry2, colL + colC - 2, rowH2 - 1, isSel ? wtRowSel : (rowHov ? wtRowBg : wtPanel));
                if (isSel) u.rect(mx, ry2, 2.5f * s, rowH2 - 1, ident::Accent);

                const char* rName = (r < 4) ? kPre[r].name : "Custom Loadout";
                u.text(mx + 8 * s, ry2 + 6 * s, rName, isSel ? wtVal : ident::TextDim, std::max(1, sm - 1), false);

                // Draw 5 horizontal pylon matrix cells (L-Outer, L-Inner, Center CMDS, R-Inner, R-Outer)
                for (int c = 0; c < 5; ++c) {
                    float cx0 = xC + c * cellW;
                    int iconType = 0;
                    if (c == 2) iconType = 3; // Centerline CMDS Flares/Chaff
                    else {
                        int pIdx = (c < 2) ? c : (c - 1);
                        iconType = (r < 4) ? kPre[r].slots[pIdx] : av_.pylonSlot[pIdx];
                    }
                    bool cHov = (r == 4 && c != 2) && u.mouseX() >= cx0 && u.mouseX() < cx0 + cellW && u.mouseY() >= ry2 && u.mouseY() < ry2 + rowH2;
                    u.rect(cx0 + 1, ry2 + 1, cellW - 2, rowH2 - 2, cHov ? col::rgba(62, 78, 96, 240) : (iconType ? wtCell : col::rgba(20, 25, 31, 180)));
                    u.frame(cx0 + 1, ry2 + 1, cellW - 2, rowH2 - 2, std::max(1.0f, s * 0.4f), cHov ? ident::AccentHi : col::rgba(48, 58, 70, 140));
                    if (iconType > 0) {
                        drawWeaponIcon(cx0 + cellW * 0.5f, ry2 + rowH2 * 0.5f, rowH2 * 0.85f, iconType, isSel || r == 4);
                    }
                    // Click individual pylon in Custom Loadout row to cycle Empty -> AIM-9M -> GBU-12!
                    if (r == 4 && c != 2 && u.clickInRect(cx0, ry2, cellW, rowH2)) {
                        int pIdx = (c < 2) ? c : (c - 1);
                        av_.pylonSlot[pIdx] = (av_.pylonSlot[pIdx] + 1) % 3;
                        av_.loadoutPreset = 4;
                        applyLoadout(p);
                    }
                }
                // Click preset row (0..3) to immediately load that preset onto the 3D jet!
                if (r < 4 && u.clickInRect(mx, ry2, colL + colC, rowH2)) {
                    av_.loadoutPreset = r;
                    for (int k = 0; k < 4; ++k) av_.pylonSlot[k] = kPre[r].slots[k];
                    applyLoadout(p);
                }
            }

            // Right Spec Delta Panel (exact War Thunder format!)
            int nAim = 0, nGbu = 0;
            for (int k = 0; k < 4; ++k) { if (av_.pylonSlot[k] == 1) ++nAim; else if (av_.pylonSlot[k] == 2) ++nGbu; }
            float rx2 = xR + 9 * s, rySpec = my + 8 * s;
            int sSm = std::max(1, sm - 1);
            if (nAim > 0) {
                std::snprintf(b, sizeof(b), "AIM-9M Sidewinder air-to-air missiles x%d", nAim);
                u.text(rx2, rySpec, b, wtVal, sSm, false); rySpec += 11 * s;
            }
            if (nGbu > 0) {
                std::snprintf(b, sizeof(b), "GBU-12 Paveway II guided bombs x%d", nGbu);
                u.text(rx2, rySpec, b, wtVal, sSm, false); rySpec += 11 * s;
            }
            std::snprintf(b, sizeof(b), "Countermeasures (Flares/Chaff) x%d", av_.flarePack);
            u.text(rx2, rySpec, b, wtVal, sSm, false); rySpec += 14 * s;

            // Spec changes divider + live red/green deltas
            u.rect(rx2, rySpec - 2 * s, colR - 18 * s, std::max(1.0f, s * 0.4f), wtDiv);
            u.text(rx2, rySpec + 2 * s, "Changes to specs:", ident::TextDim, sSm, false); rySpec += 13 * s;

            float dMass = nAim * 85.3f + nGbu * 227.0f + av_.flarePack * 0.25f;
            float dDrag = nAim * 0.012f + nGbu * 0.032f;
            float dSpd  = -(nAim * 12.4f + nGbu * 28.6f);
            float dClmb = -(nAim * 4.2f + nGbu * 11.8f);
            float dTurn = nAim * 0.25f + nGbu * 0.65f;
            uint32_t dCol = (dMass > 20.0f) ? col::rgba(235, 92, 82, 245) : hud;

            std::snprintf(b, sizeof(b), "+%.1f kg - to empty mass", dMass);
            u.text(rx2, rySpec, b, dCol, sSm, false); rySpec += 11 * s;
            std::snprintf(b, sizeof(b), "+%.4f - to parasite drag", dDrag);
            u.text(rx2, rySpec, b, dCol, sSm, false); rySpec += 11 * s;
            std::snprintf(b, sizeof(b), "%.1f km/h - to max speed", dSpd);
            u.text(rx2, rySpec, b, dCol, sSm, false); rySpec += 11 * s;
            std::snprintf(b, sizeof(b), "%.1f m/s - to climb rate", dClmb);
            u.text(rx2, rySpec, b, dCol, sSm, false); rySpec += 11 * s;
            std::snprintf(b, sizeof(b), "+%.1f s - to turn time", dTurn);
            u.text(rx2, rySpec, b, dCol, sSm, false);

            // Bottom Action Bar (Back [L] | CMDS 60/120 | Close)
            float barY = my + bodyH;
            u.rect(mx, barY, mw, 24 * s, col::rgba(17, 22, 28, 245));
            u.rect(mx, barY, mw, std::max(1.0f, s * 0.5f), wtDiv);

            auto wtBtn = [&](float bx, float bw, const char* lbl, bool accent) {
                bool hv = u.mouseX() >= bx && u.mouseX() <= bx + bw && u.mouseY() >= barY + 4 * s && u.mouseY() <= barY + 20 * s;
                u.rect(bx, barY + 4 * s, bw, 16 * s, hv ? col::rgba(62, 78, 96, 240) : (accent ? col::rgba(40, 56, 72, 235) : col::rgba(32, 40, 49, 230)));
                u.frame(bx, barY + 4 * s, bw, 16 * s, std::max(1.0f, s * 0.5f), hv ? ident::AccentHi : wtDiv);
                u.textCentered(bx + bw * 0.5f, barY + 8.5f * s, lbl, wtVal, sSm);
                return u.clickInRect(bx, barY + 4 * s, bw, 16 * s);
            };
            if (wtBtn(mx + 8 * s, 68 * s, "Back [L]", false)) {
                av_.loadoutOpen = false;
                audio_->play2D(SND_UI_CLICK, 0.7f, 0.9f);
            }
            std::snprintf(b, sizeof(b), "CMDS Flares: %d", av_.flarePack);
            if (wtBtn(mx + 84 * s, 108 * s, b, false)) {
                av_.flarePack = (av_.flarePack == 60) ? 120 : 60;
                applyLoadout(p);
            }
            u.text(mx + 202 * s, barY + 8.5f * s, "[Space] Seeker/Fire   [U] Switch Wpn   [E] Flares", ident::TextDim, sSm, false);
            if (wtBtn(mx + mw - 76 * s, 68 * s, "Apply", true)) {
                applyLoadout(p);
                av_.loadoutOpen = false;
            }
        }
    }
    // blackout / redout (tunnel vision closing in, then the screen goes dark)
    {
        float bo = sstep(0.25f, 1.0f, gStress_), ro = sstep(0.2f, 1.0f, redStress_);
        if (bo > 0.01f || ro > 0.01f) {
            uint32_t c0 = bo >= ro ? col::Black : col::rgba(140, 0, 0, 255);
            float a = std::max(bo, ro);
            int rings = 10;
            for (int k = 0; k < rings; ++k) {
                float t = (float)k / rings;
                float al = std::clamp(a * (1.0f - t) * 0.5f + (a > 0.9f ? (a - 0.9f) * 10.0f : 0.0f), 0.0f, 1.0f);
                float band = (W + H) * 0.02f * (1 + k);
                u.rect(0, 0, W, band, col::alpha(c0, al));
                u.rect(0, H - band, W, band, col::alpha(c0, al));
                u.rect(0, 0, band, H, col::alpha(c0, al));
                u.rect(W - band, 0, band, H, col::alpha(c0, al));
            }
            if (a > 0.85f) u.rect(0, 0, W, H, col::alpha(c0, std::min(1.0f, (a - 0.85f) / 0.15f)));
        }
    }

    // Projected 3D Laser Lock Diamond Marker (visible in chase, cockpit, AND TGP!)
    if (laserLocked_) {
        float lx, ly;
        if (projectToScreen(laserTarget_, lx, ly)) {
            uint32_t lcol = col::rgba(80, 255, 110, 235);
            float sz = 7.0f * s;
            u.rect(lx - sz, ly - s * 0.6f, sz * 2, s * 1.2f, lcol);
            u.rect(lx - s * 0.6f, ly - sz, s * 1.2f, sz * 2, lcol);
            u.rect(lx - sz, ly - sz, sz * 2, s, lcol);
            u.rect(lx - sz, ly + sz - s, sz * 2, s, lcol);
            u.rect(lx - sz, ly - sz, s, sz * 2, lcol);
            u.rect(lx + sz - s, ly - sz, s, sz * 2, lcol);
            float distL = length(laserTarget_ - p.fm.pos);
            std::snprintf(b, sizeof(b), "LSR %.0fm", distL);
            u.textCentered(lx, ly + sz + 4 * s, b, lcol, ts);
        }
    }

    // Targeting Pod (Key 8) Tactical HUD Overlay
    if (tpodOn_) {
        uint32_t tcol = col::rgba(90, 255, 120, 220);
        float cx = W * 0.5f, cy = H * 0.5f;
        // Subtle green tactical border vignette + corner brackets
        float pad = 28 * s, brk = 24 * s;
        u.rect(pad, pad, brk, 2 * s, tcol); u.rect(pad, pad, 2 * s, brk, tcol);
        u.rect(W - pad - brk, pad, brk, 2 * s, tcol); u.rect(W - pad - 2 * s, pad, 2 * s, brk, tcol);
        u.rect(pad, H - pad - 2 * s, brk, 2 * s, tcol); u.rect(pad, H - pad - brk, 2 * s, brk, tcol);
        u.rect(W - pad - brk, H - pad - 2 * s, brk, 2 * s, tcol); u.rect(W - pad - 2 * s, H - pad - brk, 2 * s, brk, tcol);
        // Center tracking gate & crosshair
        float gate = 18 * s;
        u.rect(cx - gate - 26 * s, cy - s * 0.5f, 22 * s, s, tcol);
        u.rect(cx + gate + 4 * s,  cy - s * 0.5f, 22 * s, s, tcol);
        u.rect(cx - s * 0.5f, cy - gate - 26 * s, s, 22 * s, tcol);
        u.rect(cx - s * 0.5f, cy + gate + 4 * s,  s, 22 * s, tcol);
        u.rect(cx - gate, cy - gate, 7 * s, s, tcol); u.rect(cx - gate, cy - gate, s, 7 * s, tcol);
        u.rect(cx + gate - 7 * s, cy - gate, 7 * s, s, tcol); u.rect(cx + gate - s, cy - gate, s, 7 * s, tcol);
        u.rect(cx - gate, cy + gate - s, 7 * s, s, tcol); u.rect(cx - gate, cy + gate - 7 * s, s, 7 * s, tcol);
        u.rect(cx + gate - 7 * s, cy + gate - s, 7 * s, s, tcol); u.rect(cx + gate - s, cy + gate - 7 * s, s, 7 * s, tcol);
        u.rect(cx - s, cy - s, 2 * s, 2 * s, col::rgba(255, 80, 60, 240));
        // Top-left & bottom-right telemetry
        float zoomX = 48.0f / std::max(6.0f, tpodFov_);
        std::snprintf(b, sizeof(b), "TGP  ZOOM %.1fx  %s %d", zoomX, acParts_[p.type].hasExtractedGbu ? "GBU" : "BOMB", p.bombsLeft);
        u.text(pad + 8 * s, pad + 6 * s, b, tcol, ts + 1);
        if (laserLocked_) {
            std::snprintf(b, sizeof(b), "LASER LOCKED  RNG %.0f m  [SPACE: DROP]", length(laserTarget_ - p.fm.pos));
            u.textCentered(cx, H - pad - 18 * s, b, tcol, ts + 1);
        } else {
            u.textCentered(cx, H - pad - 18 * s, "LMB / T: LOCK LASER   |   WHEEL: ZOOM   |   8: EXIT TGP", col::rgba(255, 220, 90, 230), ts);
        }
    }

    // hints
    float hy = H * 0.72f;
    for (const auto& h : hints_) {
        float a = std::min(1.0f, h.second);
        u.textCentered(W * 0.5f, hy, h.first, col::alpha(col::White, a), ts);
        hy += 11 * s;
    }
    if (flightDebug_) drawFlightDebug();
}

// F4: the forces, moments and every aerodynamic section, for checking the flight model.
void Game::drawFlightDebug() {
    Ui& u = ui_;
    const float s = (float)u.scale();
    const float W = (float)u.width();
    Plane& p = planes_[myPlane_];
    const AircraftDef& d = acDefs_[p.type];
    const FlightModel& fm = p.fm;
    int ts = std::max(1, (int)s - 1 + (s >= 3 ? 0 : 0));
    float x = W - 250 * s, y = 50 * s, lh = 9 * s;
    u.rect(x - 4 * s, y - 4 * s, 246 * s, (26 + (float)d.surfaces.size()) * lh + 8 * s, col::rgba(0, 0, 0, 160));
    char b[200];
    auto row = [&](const char* t, uint32_t c = col::White) { u.text(x, y, t, c, ts); y += lh; };
    const char* modeTag = settings_.gameplay.flightRealism == 0 ? "ARCADE"
                        : (settings_.gameplay.flightRealism == 1 ? "REALISTIC" : "SIMULATOR");
    std::snprintf(b, sizeof(b), "%s  %.0f kg  %s", d.name.c_str(), fm.mass(), modeTag);
    row(b, col::Yellow);
    Atmosphere atm = isa(fm.pos.y);
    std::snprintf(b, sizeof(b), "rho %.3f  T %.0f K  a %.0f m/s  q %.0f Pa", atm.rho, atm.T, atm.a, 0.5f * atm.rho * fm.tas() * fm.tas());
    row(b);
    std::snprintf(b, sizeof(b), "IAS %.0f TAS %.0f km/h  M %.3f", fm.ias() * 3.6f, fm.tas() * 3.6f, fm.mach());
    row(b);
    std::snprintf(b, sizeof(b), "alpha %+.1f  beta %+.1f deg  nz %+.2f G", fm.alpha / kDeg2Rad, fm.beta / kDeg2Rad, fm.gLoad);
    row(b);
    std::snprintf(b, sizeof(b), "p %+.0f q %+.0f r %+.0f deg/s", fm.rollRate() / kDeg2Rad, fm.pitchRate() / kDeg2Rad, fm.yawRate() / kDeg2Rad);
    row(b);
    std::snprintf(b, sizeof(b), "pitch %+.1f bank %+.1f hdg %.0f", fm.pitchDeg(), fm.bankDeg(), fm.heading());
    row(b);
    std::snprintf(b, sizeof(b), "stick P %+.2f R %+.2f Y %+.2f thr %.2f", p.in.pitch, p.in.roll, p.in.yaw, p.in.throttle);
    row(b);
    std::snprintf(b, sizeof(b), "surf elev %+.2f ail %+.2f rud %+.2f flap %.2f", fm.elev, fm.ail, fm.rud, fm.flaps);
    row(b);
    std::snprintf(b, sizeof(b), "thrust %.1f kN  power %.0f kW  fuel %.0f kg", fm.thrust / 1000.0f, fm.enginePower / 1000.0f, fm.fuel);
    row(b);
    auto vrow = [&](const char* name, const Vec3& v, float k, const char* unit) {
        std::snprintf(b, sizeof(b), "%-7s %+8.1f %+8.1f %+8.1f %s", name, -v.x * k, v.y * k, v.z * k, unit);
        row(b);
    };
    row("body axes:      right      up    fwd", col::Gray);
    vrow("aero", fm.aeroForce, 1e-3f, "kN");
    vrow("thrust", fm.thrustForce, 1e-3f, "kN");
    vrow("gear", fm.gearForce, 1e-3f, "kN");
    vrow("total", fm.totalForce, 1e-3f, "kN");
    std::snprintf(b, sizeof(b), "moment  roll %+.1f pitch %+.1f yaw %+.1f kNm", fm.totalMoment.z * 1e-3f, -fm.totalMoment.x * 1e-3f, -fm.totalMoment.y * 1e-3f);
    row(b);
    std::snprintf(b, sizeof(b), "damage W %.2f T %.2f E %.2f  G-stress %.2f", fm.damageWings, fm.damageTail, fm.damageEngine, gStress_);
    row(b);
    std::snprintf(b, sizeof(b), "wheels on ground %d  gear %.2f", fm.wheelsOnGround(), fm.gear);
    row(b);
    row("section       alpha    CL     q kPa", col::Gray);
    const auto& info = fm.sections();
    for (size_t i = 0; i < info.size() && i < d.surfaces.size(); ++i) {
        std::snprintf(b, sizeof(b), "%-12s %+6.1f %+6.2f %6.1f %s", d.surfaces[i].name.c_str(), info[i].alpha / kDeg2Rad, info[i].cl, info[i].q / 1000.0f,
                      info[i].stalled ? "STALL" : "");
        row(b, info[i].stalled ? col::Red : col::White);
    }
    // section markers on the aircraft: green attached, red stalled, line = lift + drag direction
    for (size_t i = 0; i < info.size(); ++i) {
        Vec3 wp = fm.worldPoint(info[i].pos);
        float sx, sy, ex, ey;
        if (!projectToScreen(wp, sx, sy)) continue;
        uint32_t c = info[i].stalled ? col::Red : col::Green;
        u.rect(sx - s, sy - s, 2 * s, 2 * s, c);
        Vec3 fw = fm.rot.rotate(info[i].force);
        float mag = length(fw);
        if (mag < 1.0f) continue;
        Vec3 tip = wp + fw / mag * std::min(6.0f, mag / (fm.mass() * 9.81f) * 20.0f);
        if (projectToScreen(tip, ex, ey)) {
            int n = 12;
            for (int k = 1; k <= n; ++k) u.rect(sx + (ex - sx) * k / n - s * 0.5f, sy + (ey - sy) * k / n - s * 0.5f, s, s, col::alpha(c, 0.8f));
        }
    }
}

}  // namespace ag
