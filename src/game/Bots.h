// Phase 6: Tactical AI (Enemy Militia Bots & Friendly Hostages), Sight + Explosion
// Hearing Perception, Alert/Cover/Flee States, Coarse Dynamic 2m Nav Grid, and
// Quality-Scaled Per-Frame Budgets.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "assets/ModelPak.h"
#include "core/Math.h"
#include "game/FrameData.h"
#include "game/MeshBank.h"

namespace ag {

class Simulation;
class Interiors;

enum class BotState : int {
    Patrol = 0, Alert = 1, Combat = 2, Cover = 3, Flee = 4,
    HostageWait = 5, HostageFollow = 6, HostageRescued = 7
};

struct Bot {
    Vec3 pos{0, 0, 0}, homePos{0, 0, 0}, vel{0, 0, 0};
    Vec3 lastHeardPos{0, 0, 0};
    float yaw = 0.0f;
    float hp = 100.0f, maxHp = 100.0f;
    float fireTimer = 1.0f;
    float stateTimer = 0.0f;
    float walkPhase = 0.0f;
    bool alive = true;
    bool isHostage = false;
    bool alerted = false;
    BotState state = BotState::Patrol;
};

struct BotTracer {
    Vec3 a, b;
    float life = 0.0f;
};

class BotSystem {
public:
    using DamagePlayerFn = std::function<void(float dmg, const char* cause)>;
    using EnemyKillFn = std::function<void(bool headshot)>;
    using HostageFn = std::function<void()>;

    void init(MeshBank& bank);
    void clear();
    void spawnEncounter(const Vec3& center, int enemyCount, int hostageCount, int tier,
                        int qualityPreset, Simulation* sim);
    void onExplosion(const Vec3& pos, float radius, float power, const EnemyKillFn& onEnemyKill,
                     const HostageFn& onHostageKill);
    // Raycast player gunfire against bots (with 2.5x headshot detection)
    bool raycastBullet(const Vec3& from, const Vec3& dir, float maxDist, float baseDmg,
                       const EnemyKillFn& onEnemyKill, const HostageFn& onHostageKill, Vec3& outHit);

    void step(float dt, const Vec3& playerPos, bool playerProtected, int difficulty, int qualityPreset,
              Simulation* sim, const DamagePlayerFn& onDamagePlayer, const HostageFn& onHostageRescue,
              const Interiors* interiors = nullptr);
    void emitFrame(FrameData& f, const ModelPak& pak, const Vec3& camPos, int qualityPreset) const;

    const std::vector<Bot>& bots() const { return bots_; }
    std::vector<Bot>& bots() { return bots_; }
    int aliveEnemies() const;
    int unrescuedHostages() const;

private:
    static constexpr int kNavN = 64;        // 64x64 cells @ 2m = 128m x 128m coarse nav window
    static constexpr float kNavCell = 2.0f;
    void rebuildNavGrid(const Vec3& center, Simulation* sim);
    bool navWalkable(float wx, float wz) const;
    float sampleGround(Simulation* sim, float x, float z, float refY) const;

    std::vector<Bot> bots_;
    std::vector<BotTracer> tracers_;
    int procEnemy_ = -1;
    int procHostage_ = -1;

    Vec3 navOrigin_{0, 0, 0};
    bool navValid_ = false;
    std::vector<uint8_t> navBlocked_;
    std::vector<float> navHeight_;
    uint32_t rng_ = 0xB0751234u;
    float frand() { rng_ = rng_ * 1664525u + 1013904223u; return ((rng_ >> 8) & 0xFFFF) / 65535.0f; }
};

}  // namespace ag
