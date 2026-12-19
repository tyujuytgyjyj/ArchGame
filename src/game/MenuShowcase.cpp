// Main-menu showcase: a live, directed cinematic of the city behind the menu (no vehicles).
// Four shots chosen from the map data when it loads:
//   1. a low street-level shot up a skyscraper canyon in a black thunderstorm (wet streets,
//      distant lightning),
//   2. a staged structural demolition of a mid-rise at golden hour, slightly slowed down,
//   3. the coast at sunset (sea, beach, the buildings above it),
//   4. a wide aerial of the skyline.
// Each shot streams its area, fades in, moves the camera on a slow dolly / pan and fades out.
// The demolition is undone (pieces, fires, edits) before anyone can play there.
#include <algorithm>
#include <cmath>

#include "core/Log.h"
#include "game/Game.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

namespace {
float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3 - 2 * t); }
float boxDistXZ(const world::Building& b, float x, float z) {
    float dx = std::max({b.x0 - x, 0.0f, x - b.x1}), dz = std::max({b.z0 - z, 0.0f, z - b.z1});
    return std::hypot(dx, dz);
}
const char* kShotNames[4] = {"DOWNTOWN  /  SUNRISE", "STRUCTURAL FAILURE  /  MORNING", "COASTLINE  /  SUNSET",
                             "SKYLINE  /  MORNING AERIAL"};
}  // namespace

const char* Game::menuShotName() const {
    if (menuShot_ < 0 || menuShot_ >= (int)shots_.size()) return "";
    return kShotNames[std::clamp(shots_[menuShot_].kind, 0, 3)];
}

void Game::buildShowcase() {
    shots_.clear();
    if (!sim_) return;
    const world::World& W = sim_->data();
    const auto& B = W.buildings;
    const auto& rp = W.roadPoints;
    if (B.empty()) return;
    float sea = W.terrain.seaLevel;
    auto height = [](const world::Building& b) { return b.topY - b.baseY; };
    // downtown: the 25 tallest buildings
    std::vector<int> order(B.size());
    for (size_t i = 0; i < B.size(); ++i) order[i] = (int)i;
    std::sort(order.begin(), order.end(), [&](int a, int b) { return height(B[a]) > height(B[b]); });
    Vec3 down;
    int nTall = std::min<int>(25, (int)order.size());
    for (int i = 0; i < nTall; ++i) {
        const world::Building& b = B[order[i]];
        down = down + Vec3((b.x0 + b.x1) * 0.5f, b.baseY, (b.z0 + b.z1) * 0.5f);
    }
    down = down / (float)std::max(1, nTall);
    // nearest usable road point to a building (on the street, not on a bridge deck)
    auto streetNear = [&](const world::Building& b, float dMin, float dMax, Vec3& out) {
        float best = 1e9f;
        for (const world::RoadPoint& p : rp) {
            if (p.flags & 1u) continue;
            float d = boxDistXZ(b, p.x, p.z);
            if (d < dMin || d > dMax) continue;
            // not inside another building
            bool blocked = false;
            for (int k = 0; k < (int)B.size() && !blocked; k += 1) {
                const world::Building& o = B[k];
                if (std::fabs((o.x0 + o.x1) * 0.5f - p.x) > 80.0f || std::fabs((o.z0 + o.z1) * 0.5f - p.z) > 80.0f) continue;
                blocked = p.x > o.x0 - 1.5f && p.x < o.x1 + 1.5f && p.z > o.z0 - 1.5f && p.z < o.z1 + 1.5f;
            }
            if (blocked) continue;
            if (d < best) { best = d; out = Vec3(p.x, p.y, p.z); }
        }
        return best < 1e8f;
    };
    // 1. thunderstorm in the skyscraper canyon
    {
        for (int i = 0; i < nTall; ++i) {
            const world::Building& b = B[order[i]];
            Vec3 cam;
            if (!streetNear(b, 14.0f, 60.0f, cam)) continue;
            Vec3 c((b.x0 + b.x1) * 0.5f, b.baseY + height(b) * 0.62f, (b.z0 + b.z1) * 0.5f);
            Vec3 flat = normalize(Vec3(c.x - cam.x, 0, c.z - cam.z));
            ShowcaseShot s;
            s.kind = 0;
            s.from0 = cam + Vec3(0, 1.75f, 0) - flat * 4.0f;
            s.from1 = cam + Vec3(0, 1.75f, 0) + flat * 5.0f;
            s.to0 = c;
            s.to1 = c + Vec3(0, height(b) * 0.06f, 0);
            s.focus = Vec3(c.x, b.baseY, c.z);
            s.hours = 6.75f;
            s.length = 11.0f;
            shots_.push_back(s);
            break;
        }
    }
    // 2. staged demolition of a mid-rise at golden hour, away from the spawn and the canyon
    {
        float bestScore = 1e9f;
        ShowcaseShot best;
        bool found = false;
        for (size_t i = 0; i < B.size(); ++i) {
            const world::Building& b = B[i];
            if (b.kind != world::BK_OFFICE && b.kind != world::BK_APARTMENT) continue;
            float h = height(b);
            if (h < 16.0f || h > 48.0f || b.floors < 5 || b.floors > 14) continue;
            Vec3 c((b.x0 + b.x1) * 0.5f, b.baseY, (b.z0 + b.z1) * 0.5f);
            if (length(Vec3(c.x - spawn_.feet.x, 0, c.z - spawn_.feet.z)) < 600.0f) continue;
            if (!shots_.empty() && length(Vec3(c.x - shots_[0].focus.x, 0, c.z - shots_[0].focus.z)) < 260.0f) continue;
            float score = length(Vec3(c.x - down.x, 0, c.z - down.z));
            if (score > bestScore) continue;
            Vec3 cam;
            if (!streetNear(b, 38.0f, 95.0f, cam)) continue;
            Vec3 flat = normalize(Vec3(c.x - cam.x, 0, c.z - cam.z));
            Vec3 side(-flat.z, 0, flat.x);
            ShowcaseShot s;
            s.kind = 1;
            s.from0 = cam + Vec3(0, 10.0f, 0) - side * 5.0f;
            s.from1 = cam + Vec3(0, 12.0f, 0) + side * 5.0f;
            s.to0 = c + Vec3(0, h * 0.42f, 0);
            s.to1 = c + Vec3(0, h * 0.3f, 0);
            s.focus = c;
            s.building = (int)i;
            s.hours = 10.20f;
            s.length = 12.0f;
            best = s;
            bestScore = score;
            found = true;
        }
        if (found) shots_.push_back(best);
    }
    // 3. the coast at sunset: a beach point with open sea on one side and tall buildings inland
    if (activeMap_.hasWater) {
        float half = W.terrain.n * W.terrain.spacing * 0.5f;
        float ox = W.terrain.originX + half, oz = W.terrain.originZ + half;
        float bestScore = 0;
        ShowcaseShot best;
        for (float gz = oz - half + 64; gz < oz + half - 64; gz += 48.0f)
            for (float gx = ox - half + 64; gx < ox + half - 64; gx += 48.0f) {
                float h = W.terrain.heightAt(gx, gz);
                if (h < sea + 0.4f || h > sea + 2.6f) continue;
                Vec3 seaDir;
                for (int a = 0; a < 8 && length(seaDir) < 0.5f; ++a) {
                    float ang = a * kPi / 4;
                    if (W.terrain.heightAt(gx + std::cos(ang) * 45.0f, gz + std::sin(ang) * 45.0f) < sea - 0.8f)
                        seaDir = Vec3(std::cos(ang), 0, std::sin(ang));
                }
                if (length(seaDir) < 0.5f) continue;
                Vec3 sum;
                float score = 0;
                for (int k = 0; k < nTall * 4 && k < (int)order.size(); ++k) {
                    const world::Building& b = B[order[k]];
                    Vec3 c((b.x0 + b.x1) * 0.5f, 0, (b.z0 + b.z1) * 0.5f);
                    float d = length(Vec3(c.x - gx, 0, c.z - gz));
                    if (d < 90.0f || d > 520.0f) continue;
                    score += height(b) / (1.0f + d / 200.0f);
                    sum = sum + c * height(b);
                }
                if (score <= bestScore) continue;
                Vec3 land = normalize(Vec3(sum.x / score - gx, 0, sum.z / score - gz) + Vec3(1e-3f, 0, 0));
                // look along the shore with the sea on one side and the buildings on the other
                Vec3 look = normalize(land * 0.62f + seaDir * 0.38f);
                Vec3 p(gx, h + 3.2f, gz);
                ShowcaseShot s;
                s.kind = 2;
                s.from0 = p - land * 6.0f;
                s.from1 = p - land * 6.0f + Vec3(-look.z, 0, look.x) * 7.0f;
                s.to0 = p + look * 220.0f + Vec3(0, 22.0f, 0);
                s.to1 = p + normalize(look + seaDir * 0.22f) * 220.0f + Vec3(0, 18.0f, 0);
                s.focus = p;
                s.hours = 17.95f;
                s.length = 11.0f;
                best = s;
                bestScore = score;
            }
        if (bestScore > 0) shots_.push_back(best);
    }
    // 4. the skyline from the air
    {
        Vec3 toSpawn = normalize(Vec3(spawn_.feet.x - down.x, 0, spawn_.feet.z - down.z) + Vec3(1e-3f, 0, 0));
        float a0 = std::atan2(toSpawn.z, toSpawn.x) + 0.6f;
        float tallest = nTall > 0 ? height(B[order[0]]) : 60.0f;
        ShowcaseShot s;
        s.kind = 3;
        float r = 900.0f, hgt = std::max(260.0f, tallest * 1.6f);
        s.from0 = down + Vec3(std::cos(a0) * r, hgt, std::sin(a0) * r);
        s.from1 = down + Vec3(std::cos(a0 + 0.13f) * r * 0.94f, hgt * 0.95f, std::sin(a0 + 0.13f) * r * 0.94f);
        s.to0 = down + Vec3(0, tallest * 0.45f, 0);
        s.to1 = down + Vec3(0, tallest * 0.4f, 0);
        s.focus = down;
        s.hours = 8.80f;
        s.length = 11.0f;
        shots_.push_back(s);
    }
    logf("menu showcase: %d shots", (int)shots_.size());
}

void Game::restoreShowcaseDemolition() {
    if (!demolitionDone_ || demolitionBuilding_ < 0 || !sim_) return;
    const world::Building& b = sim_->data().buildings[demolitionBuilding_];
    Destruction& D = sim_->destruction();
    D.flush(240);
    Vec3 mn(b.x0 - 60.0f, b.baseY - 40.0f, b.z0 - 60.0f), mx(b.x1 + 60.0f, b.topY + 60.0f, b.z1 + 60.0f);
    int bodies = D.clearArea(mn, mx);
    int chunks = sim_->voxels().discardEdits((int)std::floor(mn.x / VS), (int)std::floor(mn.z / VS), (int)std::floor(mx.x / VS),
                                             (int)std::floor(mx.z / VS));
    particles_.clear();
    demolitionDone_ = false;
    logf("menu showcase: demolition restored (%d pieces removed, %d edited chunks discarded)", bodies, chunks);
}

void Game::endMenuShowcase() {
    if (!showcaseActive_) return;
    restoreShowcaseDemolition();
    showcaseActive_ = false;
    hideVehicles_ = false;
    menuShot_ = -1;
    if (savedHours_ >= 0) hours_ = savedHours_;
    savedHours_ = -1;
    static const float coverage[4] = {0.18f, 0.42f, 0.6f, 0.82f};
    weather_.release();
    weather_.reset((uint32_t)(nowSeconds() * 1000.0) ^ 0x51F7u, coverage[std::clamp(settings_.gameplay.weather, 0, 3)]);
    demolishedTons_ = demolishedShown_ = 0;
}

// Runs every frame in the main menu, map select and briefing. Returns the streaming focus.
Vec3 Game::updateMenuShowcase(float dt) {
    if (!showcaseActive_) {
        showcaseActive_ = true;
        savedHours_ = hours_;
        if (shots_.empty()) buildShowcase();
        menuShot_ = -1;
        shotPhase_ = 2;
        menuShotTime_ = 0;
    }
    hideVehicles_ = true;
    if (shots_.empty()) {   // a map without buildings: the old slow orbit around the spawn
        menuOrbit_ += dt * 0.035f;
        Vec3 target = spawn_.feet + Vec3(0, 8.0f, 0);
        camPos_ = target + Vec3(std::sin(menuOrbit_) * 85.0f, 32.0f, std::cos(menuOrbit_) * 85.0f);
        camFwd_ = normalize(target - camPos_);
        camUp_ = Vec3(0, 1, 0);
        menuFade_ = 1;
        return spawn_.feet;
    }
    menuShotTime_ += dt;
    // phase 0: streaming the next shot (black); 1: playing; 2: switch to the next shot
    if (shotPhase_ == 2) {
        menuShot_ = (menuShot_ + 1) % (int)shots_.size();
        shotPhase_ = 0;
        menuShotTime_ = 0;
        strikeTimer_ = 2.0f;
    }
    const ShowcaseShot& s = shots_[menuShot_];
    if (shotPhase_ == 0) {
        menuFade_ = std::max(0.0f, menuFade_ - dt * 2.5f);
        // the last shot's demolition is undone while the screen is dark
        if (demolitionDone_ && (sim_->destruction().idle() || menuShotTime_ > 4.0f)) restoreShowcaseDemolition();
        const WorldStats& ws = sim_->voxels().stats();
        bool ready = menuShotTime_ > 0.6f && ws.pendingRegions == 0 && sim_->meshes().backlog() < 6 && !demolitionDone_;
        if (ready || menuShotTime_ > 12.0f) {
            shotPhase_ = 1;
            menuShotTime_ = 0;
            demolitionTimer_ = s.kind == 1 ? 2.6f : -1.0f;
        }
    } else {
        float fadeIn = std::min(1.0f, menuShotTime_ / 1.4f);
        float fadeOut = std::min(1.0f, (s.length - menuShotTime_) / 1.0f);
        menuFade_ = std::clamp(std::min(fadeIn, fadeOut), 0.0f, 1.0f);
        if (menuShotTime_ >= s.length) shotPhase_ = 2;
    }
    // the look of the shot
    switch (s.kind) {
    case 0: weather_.hold(WeatherState::Clear, 0.22f, 0.0f, 0.0f, 0.0f); break;
    case 1: weather_.hold(WeatherState::Clear, 0.25f, 0.0f, 0.0f, 0.0f); break;
    case 2: weather_.hold(WeatherState::Clear, 0.30f, 0.0f, 0.0f, 0.0f); break;
    default: weather_.hold(WeatherState::Clear, 0.20f, 0.0f, 0.0f, 0.0f); break;
    }
    hours_ = s.hours;
    float t = shotPhase_ == 1 ? smooth01(menuShotTime_ / s.length) : 0.0f;
    camPos_ = lerp(s.from0, s.from1, t);
    Vec3 target = lerp(s.to0, s.to1, t);
    camFwd_ = normalize(target - camPos_);
    camUp_ = Vec3(0, 1, 0);
    // Sunrise canyon shot: clear morning skies, no storm or lightning.
    // the staged demolition: every ground-floor column and wall is cut at once, the block drops
    if (s.kind == 1 && shotPhase_ == 1 && demolitionTimer_ > 0) {
        demolitionTimer_ -= dt;
        const world::Building* bp = s.building >= 0 ? &sim_->data().buildings[s.building] : nullptr;
        // never touch a building the player already damaged (its edits must stay)
        if (demolitionTimer_ <= 0 && bp &&
            sim_->voxels().hasEdits((int)std::floor((bp->x0 - 60) / VS), (int)std::floor((bp->z0 - 60) / VS),
                                    (int)std::floor((bp->x1 + 60) / VS), (int)std::floor((bp->z1 + 60) / VS)))
            bp = nullptr;
        if (demolitionTimer_ <= 0 && bp) {
            const world::Building& b = *bp;
            Destruction& D = sim_->destruction();
            for (float z = b.z0 + 1.5f; z < b.z1 - 0.5f; z += 2.8f)
                for (float x = b.x0 + 1.5f; x < b.x1 - 0.5f; x += 2.8f)
                    D.carve(Vec3(x, b.baseY + 1.9f, z), 2.1f, 3.0f, false);
            Vec3 c((b.x0 + b.x1) * 0.5f, b.baseY + 2.0f, (b.z0 + b.z1) * 0.5f);
            for (int k = 0; k < 4; ++k) {
                Vec3 p(k & 1 ? b.x1 : b.x0, b.baseY + 2.0f, k & 2 ? b.z1 : b.z0);
                particles_.explosion(p, 2.4f);
            }
            audio_->play(SND_EXPLOSION_LARGE, c, 1.0f, 0.95f, SndCat::Effects, 40.0f);
            demolitionBuilding_ = s.building;
            demolitionDone_ = true;
        }
    }
    return s.focus;
}

}  // namespace ag
