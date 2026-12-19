#include "game/Objectives.h"

#include <algorithm>
#include <cmath>

namespace ag {

namespace {
float distXZ(const Vec3& a, const Vec3& b) {
    float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}
}  // namespace

void ObjectiveManager::init(const world::MapInfo& map, int preset, bool sandboxMode) {
    map_ = map;
    preset_ = std::clamp(preset, 0, 3);
    sandbox_ = sandboxMode;
    reset();
}

void ObjectiveManager::reset() {
    objs_.clear();
    events_.clear();
    elapsed_ = 0.0f;
    alarmActive_ = false;
    alarmRemaining_ = 0.0f;
    alarmTotal_ = 0.0f;
    missionComplete_ = false;
    missionFailed_ = false;
    earnedMedal_ = 0;
    failReason_.clear();

    // Scale guard counts with quality preset (Low = 0.65x, Medium = 1.0x, High/Ultra = 1.25x)
    static const float kGuardScale[4] = {0.65f, 1.0f, 1.25f, 1.35f};
    float gs = kGuardScale[std::clamp(preset_, 0, 3)];

    for (const auto& def : map_.objectives) {
        ObjectiveRuntime rt;
        rt.def = def;
        rt.state = ObjState::Active;
        if (def.type == world::ObjectiveType::ClearEnemies) {
            rt.scaledTargetCount = std::max(2, (int)std::round(std::max(1, def.targetCount) * gs));
        } else {
            rt.scaledTargetCount = std::max(0, def.targetCount);
        }
        objs_.push_back(std::move(rt));
    }

    // Queue initial guard spawns for any ClearEnemies objectives
    for (auto& o : objs_) {
        if (o.def.type == world::ObjectiveType::ClearEnemies && o.scaledTargetCount > 0) {
            o.guardsSpawned = true;
            ObjectiveEvent ev;
            ev.type = ObjectiveEvent::SpawnGuards;
            ev.pos = o.def.targetPos;
            ev.count = o.scaledTargetCount;
            ev.text = o.def.title;
            events_.push_back(std::move(ev));
        }
    }
}

std::vector<ObjectiveEvent> ObjectiveManager::drainEvents() {
    std::vector<ObjectiveEvent> out;
    out.swap(events_);
    return out;
}

void ObjectiveManager::completeObj(ObjectiveRuntime& o) {
    if (o.state != ObjState::Active) return;
    o.state = ObjState::Completed;
    ObjectiveEvent ev;
    ev.type = ObjectiveEvent::ObjCompleted;
    ev.text = o.def.title;
    ev.rewardMoney = o.def.rewardMoney;
    ev.rewardXp = o.def.rewardXp;
    events_.push_back(std::move(ev));
    checkMissionCompletion();
}

void ObjectiveManager::failObj(ObjectiveRuntime& o, const std::string& reason) {
    if (o.state != ObjState::Active) return;
    o.state = ObjState::Failed;
    ObjectiveEvent ev;
    ev.type = ObjectiveEvent::ObjFailed;
    ev.text = o.def.title + ": " + reason;
    events_.push_back(std::move(ev));
    if (!o.def.optional && !sandbox_ && !missionFailed_ && !missionComplete_) {
        missionFailed_ = true;
        failReason_ = reason;
        ObjectiveEvent mf;
        mf.type = ObjectiveEvent::MissionFailed;
        mf.text = reason;
        events_.push_back(std::move(mf));
    }
}

void ObjectiveManager::triggerStealPickup(int objIndex) {
    if (objIndex < 0 || objIndex >= (int)objs_.size()) return;
    auto& o = objs_[objIndex];
    if (o.state != ObjState::Active || o.def.type != world::ObjectiveType::StealExtract || o.itemCarried) return;
    o.itemCarried = true;
    if (o.def.alarmSeconds > 0.0f) {
        alarmActive_ = true;
        alarmTotal_ = o.def.alarmSeconds;
        alarmRemaining_ = o.def.alarmSeconds;
        ObjectiveEvent al;
        al.type = ObjectiveEvent::AlarmStarted;
        al.text = "ALARM TRIGGERED! Reach extraction before time runs out!";
        al.pos = o.def.exitPos;
        events_.push_back(std::move(al));
        if (o.def.alarmGuards > 0) {
            static const float kGuardScale[4] = {0.65f, 1.0f, 1.25f, 1.35f};
            int gc = std::max(2, (int)std::round(o.def.alarmGuards * kGuardScale[std::clamp(preset_, 0, 3)]));
            ObjectiveEvent sg;
            sg.type = ObjectiveEvent::SpawnGuards;
            sg.pos = o.def.targetPos;
            sg.count = gc;
            sg.text = "Alarm response squad";
            events_.push_back(std::move(sg));
        }
    }
}

void ObjectiveManager::update(float dt, const Vec3& playerPos, bool playerAlive) {
    if (dt <= 0.0f || objs_.empty() || missionComplete_ || missionFailed_) return;
    elapsed_ += dt;

    // Alarm countdown
    if (alarmActive_) {
        alarmRemaining_ = std::max(0.0f, alarmRemaining_ - dt);
        if (alarmRemaining_ <= 0.0f) {
            alarmActive_ = false;
            for (auto& o : objs_) {
                if (o.state == ObjState::Active && o.def.type == world::ObjectiveType::StealExtract && o.itemCarried) {
                    failObj(o, "Alarm timer expired before extraction");
                }
            }
        }
    }

    for (int i = 0; i < (int)objs_.size(); ++i) {
        auto& o = objs_[i];
        if (o.state != ObjState::Active) continue;
        switch (o.def.type) {
            case world::ObjectiveType::ReachPoint: {
                if (playerAlive && distXZ(playerPos, o.def.targetPos) <= std::max(6.0f, o.def.targetRadius)) {
                    completeObj(o);
                }
                break;
            }
            case world::ObjectiveType::StealExtract: {
                if (!o.itemCarried) {
                    if (playerAlive && distXZ(playerPos, o.def.targetPos) <= std::max(5.0f, o.def.targetRadius)) {
                        triggerStealPickup(i);
                    }
                } else {
                    if (playerAlive && distXZ(playerPos, o.def.exitPos) <= std::max(8.0f, o.def.exitRadius)) {
                        alarmActive_ = false;
                        completeObj(o);
                    }
                }
                break;
            }
            case world::ObjectiveType::SurviveTimer: {
                if (playerAlive) {
                    o.progressTime += dt;
                    if (o.progressTime >= std::max(1.0f, o.def.timerSeconds)) completeObj(o);
                }
                break;
            }
            default:
                break;
        }
    }
}

void ObjectiveManager::onDemolished(float tons, const Vec3& at) {
    if (tons <= 0.0f || objs_.empty() || missionComplete_ || missionFailed_) return;
    for (auto& o : objs_) {
        if (o.state != ObjState::Active) continue;
        float d = distXZ(at, o.def.targetPos);
        if (o.def.type == world::ObjectiveType::DestroyTarget || o.def.type == world::ObjectiveType::DestroyTonnage) {
            bool inZone = (o.def.targetRadius <= 0.0f) || (d <= o.def.targetRadius);
            if (inZone) {
                o.progressTons += tons;
                float req = std::max(1.0f, o.def.targetTons);
                if (o.progressTons >= req) completeObj(o);
            }
        } else if (o.def.type == world::ObjectiveType::ProtectAsset) {
            if (d <= std::max(12.0f, o.def.targetRadius)) {
                o.progressTons += tons;
                if (o.progressTons > std::max(1.0f, o.def.maxDamageTons)) {
                    failObj(o, "Protected asset sustained excessive damage");
                }
            }
        }
    }
}

void ObjectiveManager::onEnemyKilled(const Vec3& at) {
    if (objs_.empty() || missionComplete_ || missionFailed_) return;
    for (auto& o : objs_) {
        if (o.state != ObjState::Active || o.def.type != world::ObjectiveType::ClearEnemies) continue;
        bool inZone = (o.def.targetRadius <= 0.0f) || (distXZ(at, o.def.targetPos) <= o.def.targetRadius * 1.6f);
        if (inZone) {
            o.progressCount++;
            if (o.progressCount >= std::max(1, o.scaledTargetCount)) completeObj(o);
        }
    }
}

void ObjectiveManager::checkMissionCompletion() {
    if (missionComplete_ || missionFailed_) return;
    int primTotal = 0, primDone = 0;
    for (const auto& o : objs_) {
        if (o.def.optional) continue;
        ++primTotal;
        if (o.state == ObjState::Completed) ++primDone;
    }
    if (primTotal == 0 || primDone < primTotal) return;

    // Auto-complete any still-intact ProtectAsset bonus objectives!
    for (auto& o : objs_) {
        if (o.state == ObjState::Active && o.def.type == world::ObjectiveType::ProtectAsset) {
            o.state = ObjState::Completed;
            ObjectiveEvent ev;
            ev.type = ObjectiveEvent::ObjCompleted;
            ev.text = o.def.title;
            ev.rewardMoney = o.def.rewardMoney;
            ev.rewardXp = o.def.rewardXp;
            events_.push_back(std::move(ev));
        }
    }

    missionComplete_ = true;
    alarmActive_ = false;
    earnedMedal_ = computeMedal();
    ObjectiveEvent mc;
    mc.type = ObjectiveEvent::MissionComplete;
    mc.medal = earnedMedal_;
    mc.text = std::string("MAP OBJECTIVES COMPLETE — ") + world::medalName(earnedMedal_) + " MEDAL!";
    mc.rewardMoney = 1500 * earnedMedal_;
    mc.rewardXp = 150 * earnedMedal_;
    events_.push_back(std::move(mc));
}

int ObjectiveManager::computeMedal() const {
    bool allBonus = (bonusTotal() == 0) || (bonusCompleted() == bonusTotal());
    if (elapsed_ <= map_.goldSeconds && allBonus) return 3;
    if (elapsed_ <= map_.silverSeconds) return 2;
    return 1;  // Bronze for any completion
}

int ObjectiveManager::primaryCompleted() const {
    int c = 0;
    for (const auto& o : objs_) if (!o.def.optional && o.state == ObjState::Completed) ++c;
    return c;
}

int ObjectiveManager::primaryTotal() const {
    int c = 0;
    for (const auto& o : objs_) if (!o.def.optional) ++c;
    return c;
}

int ObjectiveManager::bonusCompleted() const {
    int c = 0;
    for (const auto& o : objs_) if (o.def.optional && o.state == ObjState::Completed) ++c;
    return c;
}

int ObjectiveManager::bonusTotal() const {
    int c = 0;
    for (const auto& o : objs_) if (o.def.optional) ++c;
    return c;
}

int ObjectiveManager::trackedIndex() const {
    // Prefer an active StealExtract with item carried, then first active primary, then first active bonus
    for (int i = 0; i < (int)objs_.size(); ++i)
        if (objs_[i].state == ObjState::Active && objs_[i].itemCarried) return i;
    for (int i = 0; i < (int)objs_.size(); ++i)
        if (!objs_[i].def.optional && objs_[i].state == ObjState::Active) return i;
    for (int i = 0; i < (int)objs_.size(); ++i)
        if (objs_[i].state == ObjState::Active) return i;
    return -1;
}

}  // namespace ag
