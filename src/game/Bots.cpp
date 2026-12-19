#include "game/Bots.h"
#include "game/Interiors.h"

#include <algorithm>
#include <cmath>

#include "game/Simulation.h"

namespace ag {

namespace {

void addBotBox(SmoothMesh& m, const Vec3& c, const Vec3& s, const Vec3& col, float gloss) {
    Vec3 h = s * 0.5f;
    uint32_t cc = packColor(col, gloss);
    struct F { Vec3 n; Vec3 v[4]; };
    F faces[6] = {
        {{0,0,1},  {{-h.x,-h.y,h.z},{h.x,-h.y,h.z},{h.x,h.y,h.z},{-h.x,h.y,h.z}}},
        {{0,0,-1}, {{h.x,-h.y,-h.z},{-h.x,-h.y,-h.z},{-h.x,h.y,-h.z},{h.x,h.y,-h.z}}},
        {{1,0,0},  {{h.x,-h.y,h.z},{h.x,-h.y,-h.z},{h.x,h.y,-h.z},{h.x,h.y,h.z}}},
        {{-1,0,0}, {{-h.x,-h.y,-h.z},{-h.x,-h.y,h.z},{-h.x,h.y,h.z},{-h.x,h.y,-h.z}}},
        {{0,1,0},  {{-h.x,h.y,h.z},{h.x,h.y,h.z},{h.x,h.y,-h.z},{-h.x,h.y,-h.z}}},
        {{0,-1,0}, {{-h.x,-h.y,-h.z},{h.x,-h.y,-h.z},{h.x,-h.y,h.z},{-h.x,-h.y,h.z}}}
    };
    for (int f = 0; f < 6; ++f) {
        uint32_t b = (uint32_t)m.v.size();
        for (int k = 0; k < 4; ++k) {
            Vec3 p = c + faces[f].v[k];
            m.v.push_back({p.x, p.y, p.z, faces[f].n.x, faces[f].n.y, faces[f].n.z, cc});
        }
        m.idx.insert(m.idx.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
    }
}

}  // namespace

void BotSystem::init(MeshBank& bank) {
    bots_.clear();
    tracers_.clear();
    navBlocked_.assign(kNavN * kNavN, 0);
    navHeight_.assign(kNavN * kNavN, 0.0f);
    navValid_ = false;

    auto makeHuman = [&](const char* name, const Vec3& bodyCol, const Vec3& headCol, bool gun) {
        SmoothMesh m; m.name = name;
        addBotBox(m, {0, 1.12f, 0}, {0.46f, 0.62f, 0.26f}, bodyCol, 0.2f);
        addBotBox(m, {-0.14f, 0.42f, 0}, {0.16f, 0.84f, 0.18f}, bodyCol * 0.8f, 0.2f);
        addBotBox(m, { 0.14f, 0.42f, 0}, {0.16f, 0.84f, 0.18f}, bodyCol * 0.8f, 0.2f);
        addBotBox(m, {0, 1.58f, 0}, {0.24f, 0.26f, 0.24f}, headCol, 0.25f);
        if (gun) addBotBox(m, {0.22f, 1.14f, 0.36f}, {0.06f, 0.09f, 0.76f}, {0.14f, 0.14f, 0.15f}, 0.6f);
        return bank.add(std::move(m));
    };
    procEnemy_ = makeHuman("proc_bot_enemy", {0.18f, 0.19f, 0.16f}, {0.58f, 0.45f, 0.36f}, true);
    procHostage_ = makeHuman("proc_bot_hostage", {0.14f, 0.46f, 0.88f}, {0.72f, 0.58f, 0.46f}, false);
}

void BotSystem::clear() {
    bots_.clear();
    tracers_.clear();
    navValid_ = false;
}

float BotSystem::sampleGround(Simulation* sim, float x, float z, float refY) const {
    if (!sim) return 0.0f;
    float g = std::max(sim->terrain().height(x, z), sim->data().terrain.seaLevel);
    VoxelHit vh = sim->voxels().raycast(Vec3(x, refY, z), Vec3(0, -1, 0), std::min(30.0f, std::max(2.0f, refY - g + 1.0f)));
    if (vh.hit) g = std::max(g, (vh.y + 1) * world::gVoxelSize);
    return g;
}

void BotSystem::rebuildNavGrid(const Vec3& center, Simulation* sim) {
    navOrigin_ = Vec3(center.x - kNavN * kNavCell * 0.5f, 0.0f, center.z - kNavN * kNavCell * 0.5f);
    for (int gz = 0; gz < kNavN; ++gz) {
        for (int gx = 0; gx < kNavN; ++gx) {
            float wx = navOrigin_.x + (gx + 0.5f) * kNavCell;
            float wz = navOrigin_.z + (gz + 0.5f) * kNavCell;
            int id = gz * kNavN + gx;
            if (!sim) { navBlocked_[id] = 0; navHeight_[id] = 0.0f; continue; }
            float ty = sim->terrain().height(wx, wz);
            float sea = sim->data().terrain.seaLevel;
            bool water = ty < sea;
            const float invVs = 1.0f / world::gVoxelSize;
            bool wall = sim->voxels().get((int)std::floor(wx * invVs), (int)std::floor((ty + 1.0f) * invVs), (int)std::floor(wz * invVs)) != 0;
            navBlocked_[id] = (water || wall) ? 1 : 0;
            navHeight_[id] = std::max(ty, sea);
        }
    }
    navValid_ = true;
}

bool BotSystem::navWalkable(float wx, float wz) const {
    if (!navValid_) return true;
    int gx = (int)std::floor((wx - navOrigin_.x) / kNavCell);
    int gz = (int)std::floor((wz - navOrigin_.z) / kNavCell);
    if (gx < 0 || gz < 0 || gx >= kNavN || gz >= kNavN) return true;
    return navBlocked_[gz * kNavN + gx] == 0;
}

void BotSystem::spawnEncounter(const Vec3& center, int enemyCount, int hostageCount, int tier,
                               int qualityPreset, Simulation* sim) {
    clear();
    int cap = qualityPreset <= 0 ? 12 : (qualityPreset == 1 ? 20 : (qualityPreset == 2 ? 32 : 48));
    enemyCount = std::min(enemyCount, std::max(2, cap - hostageCount));
    rebuildNavGrid(center, sim);

    for (int i = 0; i < enemyCount; ++i) {
        float ang = (float)i / std::max(1, enemyCount) * 2.0f * kPi + frand() * 0.4f;
        float rad = 10.0f + frand() * 24.0f;
        float bx = center.x + std::cos(ang) * rad;
        float bz = center.z + std::sin(ang) * rad;
        Bot b;
        b.pos = Vec3(bx, sampleGround(sim, bx, bz, center.y + 12.0f), bz);
        b.homePos = b.pos;
        b.yaw = frand() * 2.0f * kPi;
        b.maxHp = 80.0f + (float)tier * 15.0f;
        b.hp = b.maxHp;
        b.fireTimer = 0.7f + frand() * 1.1f;
        b.state = BotState::Patrol;
        bots_.push_back(b);
    }
    for (int i = 0; i < hostageCount; ++i) {
        float bx = center.x + (float)(i - hostageCount / 2) * 2.5f;
        float bz = center.z + 2.5f;
        Bot h;
        h.pos = Vec3(bx, sampleGround(sim, bx, bz, center.y + 12.0f), bz);
        h.homePos = h.pos;
        h.isHostage = true;
        h.hp = h.maxHp = 100.0f;
        h.state = BotState::HostageWait;
        bots_.push_back(h);
    }
}

void BotSystem::onExplosion(const Vec3& pos, float radius, float power, const EnemyKillFn& onEnemyKill,
                            const HostageFn& onHostageKill) {
    navValid_ = false;   // force dynamic nav grid refresh around newly carved craters/rubble
    for (auto& b : bots_) {
        if (!b.alive) continue;
        float d = length(b.pos - pos);
        if (d < radius * 2.2f) {
            float k = 1.0f - d / (radius * 2.2f);
            b.hp -= k * power * 110.0f;
            if (b.hp <= 0.0f) {
                b.alive = false;
                if (b.isHostage) { if (onHostageKill) onHostageKill(); }
                else { if (onEnemyKill) onEnemyKill(false); }
            }
        } else if (!b.isHostage && d < 180.0f) {
            // Hearing perception: explosions alert bots within 180 m!
            b.alerted = true;
            b.lastHeardPos = pos;
            if (b.state == BotState::Patrol) b.state = BotState::Alert;
        }
    }
}

bool BotSystem::raycastBullet(const Vec3& from, const Vec3& dir, float maxDist, float baseDmg,
                              const EnemyKillFn& onEnemyKill, const HostageFn& onHostageKill, Vec3& outHit) {
    float bestT = maxDist;
    int hitIdx = -1;
    bool headshot = false;
    for (int i = 0; i < (int)bots_.size(); ++i) {
        const auto& b = bots_[i];
        if (!b.alive) continue;
        Vec3 toB = (b.pos + Vec3(0, 0.95f, 0)) - from;
        float t = dot(toB, dir);
        if (t < 0.2f || t > bestT) continue;
        Vec3 closest = from + dir * t;
        float dx = closest.x - b.pos.x, dz = closest.z - b.pos.z;
        if (dx * dx + dz * dz < 0.45f * 0.45f && closest.y >= b.pos.y && closest.y <= b.pos.y + 1.80f) {
            bestT = t;
            hitIdx = i;
            headshot = (closest.y > b.pos.y + 1.38f);
            outHit = closest;
        }
    }
    if (hitIdx < 0) return false;
    Bot& b = bots_[hitIdx];
    b.hp -= headshot ? baseDmg * 2.5f : baseDmg;
    b.alerted = true;
    if (!b.isHostage) b.state = BotState::Combat;
    if (b.hp <= 0.0f) {
        b.alive = false;
        if (b.isHostage) { if (onHostageKill) onHostageKill(); }
        else { if (onEnemyKill) onEnemyKill(headshot); }
    }
    return true;
}

void BotSystem::step(float dt, const Vec3& playerPos, bool playerProtected, int difficulty, int qualityPreset,
                     Simulation* sim, const DamagePlayerFn& onDamagePlayer, const HostageFn& onHostageRescue,
                     const Interiors* interiors) {
    if (!bots_.empty() && !navValid_) rebuildNavGrid(bots_[0].homePos, sim);
    for (auto& tr : tracers_) tr.life += dt;
    tracers_.erase(std::remove_if(tracers_.begin(), tracers_.end(), [](const BotTracer& t) { return t.life > 0.08f; }), tracers_.end());

    float dmgScale = difficulty <= 0 ? 0.55f : (difficulty == 1 ? 1.0f : 1.55f);
    int budget = qualityPreset <= 0 ? 12 : (qualityPreset == 1 ? 20 : (qualityPreset == 2 ? 32 : 48));
    int processed = 0;

    for (auto& b : bots_) {
        if (!b.alive) continue;
        if (++processed > budget) break;

        if (b.isHostage) {
            float d = length(playerPos - b.pos);
            if (b.state == BotState::HostageWait && d < 8.0f) {
                b.state = BotState::HostageFollow;
                if (onHostageRescue) onHostageRescue();
            } else if (b.state == BotState::HostageFollow && d > 3.2f && d < 60.0f) {
                Vec3 dir = normalize(Vec3(playerPos.x - b.pos.x, 0, playerPos.z - b.pos.z));
                Vec3 np = b.pos + dir * (3.8f * dt);
                if (navWalkable(np.x, np.z)) {
                    b.pos.x = np.x; b.pos.z = np.z;
                    b.pos.y = sampleGround(sim, b.pos.x, b.pos.z, b.pos.y + 3.0f);
                    b.yaw = std::atan2(dir.x, dir.z);
                    b.walkPhase += dt * 6.0f;
                }
            }
            continue;
        }

        // Enemy militia bot AI
        Vec3 toP = playerPos - (b.pos + Vec3(0, 1.45f, 0));
        float distP = length(toP);
        bool canSee = (!playerProtected && distP < 110.0f);
        if (canSee && sim) {
            VoxelHit vh = sim->voxels().raycast(b.pos + Vec3(0, 1.5f, 0), toP / std::max(0.1f, distP), distP - 1.0f);
            if (vh.hit) canSee = false;
        }

        if (b.hp < b.maxHp * 0.25f) b.state = BotState::Flee;
        else if (canSee) { b.alerted = true; b.state = (distP < 18.0f) ? BotState::Cover : BotState::Combat; }
        else if (b.alerted && distP < 150.0f) b.state = BotState::Alert;
        else b.state = BotState::Patrol;

        b.stateTimer -= dt;
        Vec3 moveDir{0, 0, 0};
        float moveSpd = 0.0f;
        if (b.state == BotState::Patrol) {
            if (b.stateTimer <= 0.0f) { b.yaw += (frand() - 0.5f) * 2.2f; b.stateTimer = 2.0f + frand() * 2.5f; }
            moveDir = Vec3(std::sin(b.yaw), 0, std::cos(b.yaw));
            moveSpd = 1.8f;
        } else if (b.state == BotState::Alert) {
            Vec3 toT = (distP < 150.0f ? playerPos : b.lastHeardPos) - b.pos;
            toT.y = 0;
            if (length(toT) > 2.0f) { moveDir = normalize(toT); moveSpd = 3.2f; b.yaw = std::atan2(moveDir.x, moveDir.z); }
        } else if (b.state == BotState::Combat || b.state == BotState::Cover) {
            b.yaw = std::atan2(toP.x, toP.z);
            Vec3 side = normalize(cross(Vec3(toP.x, 0, toP.z), Vec3(0, 1, 0)));
            if (b.stateTimer <= 0.0f) { b.stateTimer = 1.4f + frand() * 1.4f; b.vel.x = (frand() < 0.5f) ? -1.0f : 1.0f; }
            moveDir = side * (b.vel.x >= 0 ? 1.0f : -1.0f);
            moveSpd = 2.4f;
            if (b.state == BotState::Cover && interiors) {
                Vec3 furnCover;
                if (interiors->findCoverNear(b.pos, playerPos, 10.0f, furnCover)) {
                    Vec3 toCov = furnCover - b.pos;
                    toCov.y = 0;
                    if (length(toCov) > 0.4f) { moveDir = normalize(toCov); moveSpd = 2.8f; }
                }
            }
            b.fireTimer -= dt;
            if (canSee && b.fireTimer <= 0.0f) {
                b.fireTimer = 0.65f + frand() * 0.75f;
                tracers_.push_back({b.pos + Vec3(0, 1.45f, 0), playerPos + Vec3((frand()-0.5f)*2.0f, 0.2f, (frand()-0.5f)*2.0f), 0.0f});
                if (frand() < std::clamp(1.0f - distP / 120.0f, 0.12f, 0.45f) && onDamagePlayer)
                    onDamagePlayer(6.0f * dmgScale, "Shot by hostile militia");
            }
        } else if (b.state == BotState::Flee) {
            Vec3 away = Vec3(b.pos.x - playerPos.x, 0, b.pos.z - playerPos.z);
            if (length(away) > 0.5f) { moveDir = normalize(away); moveSpd = 4.2f; b.yaw = std::atan2(moveDir.x, moveDir.z); }
        }

        if (moveSpd > 0.1f) {
            Vec3 np = b.pos + moveDir * (moveSpd * dt);
            if (navWalkable(np.x, np.z)) {
                b.pos.x = np.x; b.pos.z = np.z;
                b.pos.y = sampleGround(sim, b.pos.x, b.pos.z, b.pos.y + 3.0f);
                b.walkPhase += dt * moveSpd * 2.0f;
            } else {
                b.yaw += 1.57f;
            }
        }
    }
}

void BotSystem::emitFrame(FrameData& f, const ModelPak& pak, const Vec3& camPos, int qualityPreset) const {
    const CookedAsset* ca = pak.find("char_terrorist");
    for (const auto& b : bots_) {
        if (!b.alive) continue;
        float dist = length(b.pos - camPos);
        if (dist > 450.0f) continue;
        float bob = std::fabs(std::sin(b.walkPhase)) * 0.06f;
        Mat4 M = Mat4::translation(b.pos + Vec3(0, bob, 0)) * Mat4::rotationY(b.yaw);
        MeshDraw md;
        md.mesh = (!b.isHostage && ca) ? ca->pickLod(dist, qualityPreset) : (b.isHostage ? procHostage_ : procEnemy_);
        md.model = M;
        md.tint = b.isHostage ? Vec3(0.45f, 0.78f, 1.0f) : Vec3(1, 1, 1);
        f.meshes.push_back(md);
    }
    for (const auto& tr : tracers_) {
        CubeInstance ci;
        ci.p = (tr.a + tr.b) * 0.5f;
        ci.q = Quat();
        ci.half = Vec3(0.05f, 0.05f, 0.05f);
        ci.color = packColor({1.0f, 0.85f, 0.25f}, 1.0f);
        ci.flags = 1;
        f.cubes.push_back(ci);
    }
}

int BotSystem::aliveEnemies() const {
    int c = 0;
    for (const auto& b : bots_) if (b.alive && !b.isHostage) ++c;
    return c;
}

int BotSystem::unrescuedHostages() const {
    int c = 0;
    for (const auto& b : bots_) if (b.alive && b.isHostage && b.state == BotState::HostageWait) ++c;
    return c;
}

}  // namespace ag
