// Phase 8: Teardown-style per-map Objectives, Alarm Phase countdown & guard waves,
// Bronze/Silver/Gold medals, and Company economy integration.
#pragma once

#include <string>
#include <vector>

#include "core/Math.h"
#include "world/MapCatalog.h"

namespace ag {

enum class ObjState : int { Active = 0, Completed = 1, Failed = 2 };

struct ObjectiveRuntime {
    world::ObjectiveDef def;
    ObjState state = ObjState::Active;
    float progressTons = 0.0f;
    float progressTime = 0.0f;
    int progressCount = 0;
    int scaledTargetCount = 0;
    bool itemCarried = false;
    bool guardsSpawned = false;
};

struct ObjectiveEvent {
    enum Type { None, ObjCompleted, ObjFailed, AlarmStarted, SpawnGuards, MissionComplete, MissionFailed };
    Type type = None;
    std::string text;
    Vec3 pos{0, 0, 0};
    int count = 0;
    int rewardMoney = 0;
    int rewardXp = 0;
    int medal = 0;
};

class ObjectiveManager {
public:
    void init(const world::MapInfo& map, int preset, bool sandboxMode);
    void reset();

    void update(float dt, const Vec3& playerPos, bool playerAlive);
    void onDemolished(float tons, const Vec3& at);
    void onEnemyKilled(const Vec3& at);
    void triggerStealPickup(int objIndex);  // also usable by scripted tests / E key

    const std::vector<ObjectiveRuntime>& objectives() const { return objs_; }
    std::vector<ObjectiveEvent> drainEvents();

    bool hasObjectives() const { return !objs_.empty(); }
    bool missionComplete() const { return missionComplete_; }
    bool missionFailed() const { return missionFailed_; }
    const std::string& failReason() const { return failReason_; }
    float elapsedSeconds() const { return elapsed_; }
    int earnedMedal() const { return earnedMedal_; }
    int primaryCompleted() const;
    int primaryTotal() const;
    int bonusCompleted() const;
    int bonusTotal() const;
    int trackedIndex() const;

    bool alarmActive() const { return alarmActive_; }
    float alarmRemaining() const { return alarmRemaining_; }
    float alarmTotal() const { return alarmTotal_; }

private:
    void completeObj(ObjectiveRuntime& o);
    void failObj(ObjectiveRuntime& o, const std::string& reason);
    void checkMissionCompletion();
    int computeMedal() const;

    world::MapInfo map_;
    int preset_ = 0;
    bool sandbox_ = true;
    std::vector<ObjectiveRuntime> objs_;
    std::vector<ObjectiveEvent> events_;

    float elapsed_ = 0.0f;
    bool alarmActive_ = false;
    float alarmRemaining_ = 0.0f;
    float alarmTotal_ = 0.0f;
    bool missionComplete_ = false;
    bool missionFailed_ = false;
    int earnedMedal_ = 0;
    std::string failReason_;
};

}  // namespace ag
