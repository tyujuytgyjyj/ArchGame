// Safe spawning at the airbase, health, death and respawn.
//
// Spawning is a state of its own: the world is streamed around the airbase
// spawn, the game waits until the voxel regions, their static colliders, the
// terrain collision tiles and the prop colliders around the spawn exist, then
// searches a free spot on the ground (no voxels, props or loose pieces inside
// the player's capsule), lets the character settle on the ground for a moment
// and only then hands over control. The screen stays faded to black until the
// camera is at its final position, so nothing jumps.
#include <algorithm>
#include <cmath>

#include "core/Log.h"
#include "game/Game.h"

namespace ag {

static constexpr float kPlayerRadius = 0.3f, kPlayerHeight = 1.8f;

Game::SpawnPoint Game::airbaseSpawn() const {
    SpawnPoint sp;
    const world::World& W = sim_->data();
    // the airbase apron next to the HQ, facing the HQ terminal (as in the original game)
    if (!activeMap_.id.empty() && (activeMap_.spawnPos.x != 0.0f || activeMap_.spawnPos.z != 0.0f)) {
        SpawnPoint out;
        out.feet = activeMap_.spawnPos;
        out.feet.y = std::max(out.feet.y, sim_->terrain().height(out.feet.x, out.feet.z));
        out.yaw = activeMap_.spawnHeadingDeg * kDeg2Rad;
        return out;
    }
    const world::Poi* p = W.findPoi("spawn_player");
    if (!p) p = W.findPoi("hq_terminal");
    if (!p) p = W.findPoi("humvee_spawn");
    if (!p) p = W.findPoi("runway_start");
    if (p) {
        sp.feet = Vec3(p->x, p->y, p->z);
        const world::Poi* look = W.findPoi("hq_terminal");
        Vec3 d;
        if (look && (std::fabs(look->x - p->x) + std::fabs(look->z - p->z)) > 1.0f) d = Vec3(look->x - p->x, 0, look->z - p->z);
        else d = Vec3(std::cos(p->yaw), 0, -std::sin(p->yaw));   // POI yaw: facing (cos, 0, -sin)
        d = normalize(d);
        sp.yaw = std::atan2(-d.x, -d.z);   // player forward is (-sin yaw, 0, -cos yaw)
    } else {
        // no POIs (small test worlds): the old airbase coordinates
        sp.feet = Vec3(-2198.0f, 8.0f, 1945.0f);
        sp.yaw = std::atan2(-13.0f, 5.0f);
    }
    sp.feet.y = std::max(sp.feet.y, sim_->terrain().height(sp.feet.x, sp.feet.z));
    return sp;
}

void Game::beginSpawn(bool respawn) {
    endMenuShowcase();
    if (!respawn && !tut_.active)   // (the tutorial teaches these one at a time)
        hint(keyOf(ACT_HQ) + " HQ / " + keyOf(ACT_OBJECTIVES) + " objectives / " + keyOf(ACT_STORM) + " storm / " + keyOf(ACT_DEBUG_OVERLAY) +
             " telemetry / " + keyOf(ACT_CONSOLE) + " console / Esc > Settings > Controls for every key", 7.0f);
    if (!respawn && !settings_.controls.migrationNote.empty()) {
        hint(settings_.controls.migrationNote, 9.0f);
        settings_.controls.migrationNote.clear();
    }
    spawn_ = airbaseSpawn();
    state_ = GameState::Spawning;
    respawning_ = respawn;
    spawnPhase_ = 0;
    spawnTimer_ = 0;
    settleTimer_ = 0;
    spawnFade_ = 1.0f;
    settingsOpen_ = false;
    sim_->paused = false;
    if (in_) in_->releaseAll();
    pin_ = PlayerInput();
    player_.setFly(false);
    if (myPlane_ >= 0 && myPlane_ < (int)planes_.size()) planes_[myPlane_].occupied = false;
    myPlane_ = -1;
    gStress_ = redStress_ = 0;
    // park the character at the spawn so nothing pushes it around while we wait
    player_.teleport(spawn_.feet + Vec3(0, 0.05f, 0));
    player_.look(spawn_.yaw - player_.yaw(), -player_.pitch());
    camPos_ = player_.eye();
    camFwd_ = player_.forward();
    logf("spawn: %s at (%.1f %.1f %.1f)", respawn ? "respawning" : "spawning", spawn_.feet.x, spawn_.feet.y, spawn_.feet.z);
}

float Game::groundBelow(float x, float z, float fromY, bool& solidStart) {
    solidStart = false;
    const VoxelWorld& V = sim_->voxels();
    Vec3 from(x, fromY, z);
    if (V.get((int)std::floor(x / VS), (int)std::floor(fromY / VS), (int)std::floor(z / VS))) { solidStart = true; return fromY; }
    float ground = sim_->terrain().height(x, z);
    VoxelHit vh = V.raycast(from, Vec3(0, -1, 0), fromY - ground + 1.0f);
    if (vh.hit) ground = std::max(ground, (vh.y + 1) * VS);
    Physics::RayHit ph = sim_->physics().castRayNoChunks(from, Vec3(0, -1, 0), fromY - ground + 0.5f);
    if (ph.hit && tagOf(ph.userData) != BodyTag::Terrain) ground = std::max(ground, ph.point.y);
    return ground;
}

bool Game::spotClear(const Vec3& feet) {
    const VoxelWorld& V = sim_->voxels();
    // every voxel cell the capsule could touch must be empty
    const float r = kPlayerRadius + 0.1f;
    int x0 = (int)std::floor((feet.x - r) / VS), x1 = (int)std::floor((feet.x + r) / VS);
    int z0 = (int)std::floor((feet.z - r) / VS), z1 = (int)std::floor((feet.z + r) / VS);
    int y0 = (int)std::floor((feet.y + 0.05f) / VS), y1 = (int)std::floor((feet.y + kPlayerHeight + 0.15f) / VS);
    for (int y = y0; y <= y1; ++y)
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x)
                if (V.get(x, y, z)) return false;
    if (feet.y < sim_->data().terrain.seaLevel + 0.2f) return false;
    // props, loose pieces, the wrecking ball
    return !sim_->physics().capsuleBlocked(feet + Vec3(0, 0.03f, 0), kPlayerRadius + 0.05f, kPlayerHeight, 0.005f);
}

bool Game::findSafeSpot(const Vec3& want, Vec3& out) {
    // spiral outwards from the wanted spot; stay at roughly the wanted height (never on a roof)
    for (int ring = 0; ring <= 30; ++ring) {
        int steps = ring == 0 ? 1 : ring * 8;
        for (int i = 0; i < steps; ++i) {
            float a = (float)i / steps * 2.0f * kPi;
            float x = want.x + std::cos(a) * ring * 1.0f, z = want.z + std::sin(a) * ring * 1.0f;
            bool solid = false;
            float g = groundBelow(x, z, want.y + 2.5f, solid);
            if (solid || std::fabs(g - want.y) > 2.0f) continue;
            // reasonably flat: the ground under the capsule edge must not drop away
            bool flat = true;
            for (int k = 0; k < 4 && flat; ++k) {
                float ka = k * kPi * 0.5f;
                bool s2 = false;
                float g2 = groundBelow(x + std::cos(ka) * 0.35f, z + std::sin(ka) * 0.35f, g + 1.0f, s2);
                flat = !s2 && std::fabs(g2 - g) < 0.55f;
            }
            if (!flat) continue;
            Vec3 feet(x, g + 0.02f, z);
            if (!spotClear(feet)) continue;
            out = feet;
            return true;
        }
    }
    return false;
}

bool Game::spawnAreaReady(const Vec3& feet) {
    VoxelWorld& V = sim_->voxels();
    static double lastLog = 0;
    bool logNow = nowSeconds() - lastLog > 2.0;
    auto why = [&](const char* w) { if (logNow) { lastLog = nowSeconds(); logf("spawn: waiting for %s", w); } return false; };
    // voxel regions within 48 m
    const float R = 48.0f, regionM = (float)(CH * world::kRegionChunks) * VS;
    for (int rz = (int)std::floor((feet.z - R) / regionM); rz <= (int)std::floor((feet.z + R) / regionM); ++rz)
        for (int rx = (int)std::floor((feet.x - R) / regionM); rx <= (int)std::floor((feet.x + R) / regionM); ++rx)
            if (!V.regionLoaded(rx, rz)) return why("voxel regions");
    // static colliders of the chunks around the spawn are up to date
    const int cr = (int)std::ceil(24.0f / ((float)CH * VS));   // chunks (~24 m) around the spawn
    int ccx = floorDiv((int)std::floor(feet.x / VS), CH), ccy = floorDiv((int)std::floor(feet.y / VS), CH),
        ccz = floorDiv((int)std::floor(feet.z / VS), CH);
    for (int cy = ccy - 2; cy <= ccy + 3; ++cy)
        for (int cz = ccz - cr; cz <= ccz + cr; ++cz)
            for (int cx = ccx - cr; cx <= ccx + cr; ++cx) {
                VoxelChunk* c = V.chunk(cx, cy, cz);
                if (!c || c->solid == 0) continue;
                if (sim_->physics().colliderVersion(chunkKey(cx, cy, cz)) < c->version) return why("chunk colliders");
            }
    // terrain collision under and around the spawn
    TerrainSystem& T = sim_->terrain();
    int tx, tz;
    T.tileOf(feet.x, feet.z, tx, tz);
    for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            int x = tx + dx, z = tz + dz;
            if (x < 0 || z < 0 || x >= T.tilesPerSide() || z >= T.tilesPerSide()) continue;
            if (!sim_->physics().hasTerrainTile(x, z, T.tileVersion(x, z))) {
                if (logNow) logf("spawn: tile (%d,%d) any=%d version=%u tiles=%d", x, z, (int)sim_->physics().hasAnyTerrainTile(x, z),
                                 T.tileVersion(x, z), sim_->stats().terrainTiles);
                return why("terrain tiles");
            }
        }
    // prop colliders complete
    if (propsAddedLast_ != 0) return why("prop colliders");
    return true;
}

void Game::updateSpawning(float dt) {
    spawnTimer_ += dt;
    sim_->update(dt, spawn_.feet);
    propsAddedLast_ = props_.update(spawn_.feet, sim_->physics());
    particles_.update(dt, Vec3(1.5f, 0, 0.5f));
    routeFx();
    if (spawnPhase_ == 0) {
        // stream; then place. After 20 s we place anyway (with the best spot we can find).
        if (!spawnAreaReady(spawn_.feet) && spawnTimer_ < 20.0f) return;
        Vec3 feet;
        if (!findSafeSpot(spawn_.feet, feet)) {
            bool solid = false;
            float g = groundBelow(spawn_.feet.x, spawn_.feet.z, spawn_.feet.y + 60.0f, solid);
            feet = Vec3(spawn_.feet.x, g + 0.05f, spawn_.feet.z);
            logf("spawn: no free spot near the airbase spawn; using the top surface at %.1f", g);
        }
        player_.teleport(feet);
        player_.look(spawn_.yaw - player_.yaw(), -player_.pitch());
        logf("spawn: placed at (%.2f %.2f %.2f) after %.2fs", feet.x, feet.y, feet.z, spawnTimer_);
        spawnPhase_ = 1;
        settleTimer_ = 0;
        updateCamera(0.0f);
        return;
    }
    // settle: the character drops onto the ground (no input) while nearby physics calms down
    settleTimer_ += dt;
    updateCamera(dt);
    spawnFade_ = std::max(0.0f, 1.0f - settleTimer_ / 0.6f);
    if ((settleTimer_ > 0.6f && player_.onGround()) || settleTimer_ > 3.0f) {
        health_ = 100;
        regenDelay_ = 0;
        drownTime_ = 0;
        hurtFlash_ = 0;
        player_.hits().clear();
        player_.takeLanding();
        player_.takeSteps();
        state_ = GameState::Playing;
        spawnFade_ = 0;
        if (respawning_) hint("Respawned at the airbase.", 3.0f);
        else if (!tut_.active) hint("Welcome to the sandbox. 1-7 pick a tool, scroll to switch, " + keyOf(ACT_FLY) + " to fly.", 6.0f);
    }
}

// ------------------------------------------------------------------ health --

void Game::damage(float amount, const char* cause) {
    if (state_ != GameState::Playing || settings_.debug.godMode || player_.flying() || amount <= 0) return;
    health_ -= amount;
    regenDelay_ = 5.0f;
    hurtFlash_ = std::min(1.0f, hurtFlash_ + amount / 40.0f);
    shake(std::min(0.5f, amount / 80.0f));
    if (amount > 8.0f) audio_->play2D(SND_LAND, std::min(1.0f, amount / 40.0f), 0.8f, SndCat::Effects);
    if (health_ <= 0) die(cause);
}

void Game::die(const char* cause) {
    health_ = 0;
    deathCause_ = cause;
    deathTimer_ = 0;
    ++deaths_;
    state_ = GameState::Dead;
    pin_ = PlayerInput();
    if (in_) in_->releaseAll();
    logf("player died: %s", cause);
}

void Game::updateHealth(float dt) {
    hurtFlash_ = std::max(0.0f, hurtFlash_ - dt * 0.8f);
    if (settings_.debug.godMode || player_.flying()) { health_ = 100; player_.hits().clear(); return; }
    for (const PlayerHit& h : player_.hits()) damage(std::min(150.0f, h.energy / 450.0f), "Crushed by debris");
    player_.hits().clear();
    float land = player_.takeLanding();
    if (land > 3.0f) {
        audio_->play(SND_LAND, player_.feet(), std::min(1.0f, land / 10.0f));
        landDip_ = std::min(0.25f, land * 0.025f);
        // both feet slam into the sand
        Vec3 f = player_.feet(), fw = player_.flatForward();
        if (sand_ && f.y - sim_->terrain().height(f.x, f.z) < 0.3f) {
            sand_->footprint(f.x, f.z, fw.x, fw.z, true, 80.0f, 0.0f, land);
            sand_->footprint(f.x, f.z, fw.x, fw.z, false, 80.0f, 0.0f, land);
            pressScatter(f.x, f.z, fw.x, fw.z, 0.3f, true);
        }
    }
    if (land > 12.0f && !player_.swimming()) damage((land - 12.0f) * 8.0f, "Fell from a height");
    // drowning
    float sea = sim_->data().terrain.seaLevel;
    if (player_.eye().y < sea - 0.1f && sim_->terrain().height(player_.feet().x, player_.feet().z) < sea) {
        drownTime_ += dt;
        if (drownTime_ > 20.0f) damage(8.0f * dt, "Drowned");
    } else {
        drownTime_ = 0;
    }
    // fire
    fireHurt_ += dt;
    if (fireHurt_ > 0.25f && !sim_->destruction().burning().empty()) {
        fireHurt_ = 0;
        Vec3 f = player_.feet();
        int x0 = (int)std::floor((f.x - 0.6f) / VS), x1 = (int)std::floor((f.x + 0.6f) / VS);
        int z0 = (int)std::floor((f.z - 0.6f) / VS), z1 = (int)std::floor((f.z + 0.6f) / VS);
        int y0 = (int)std::floor((f.y - 0.3f) / VS), y1 = (int)std::floor((f.y + 1.9f) / VS);
        bool hot = false;
        for (int y = y0; y <= y1 && !hot; ++y)
            for (int z = z0; z <= z1 && !hot; ++z)
                for (int x = x0; x <= x1 && !hot; ++x) hot = sim_->destruction().isBurning(x, y, z);
        if (hot) damage(3.0f, "Burned");
    }
    if (player_.feet().y < -40.0f) damage(1000.0f, "Fell out of the world");
    // regeneration
    regenDelay_ -= dt;
    if (regenDelay_ <= 0 && health_ < 100) health_ = std::min(100.0f, health_ + 8.0f * dt);
}

}  // namespace ag
