// Phase 6: Dual Game Modes (Sandbox vs Company Career), Dynamic Contract Board,
// 6-Track Upgrade Tree, Demolition Combo/Streak HUD, Commander Radio, and Profile Save/Load.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"
#include "world/WorldData.h"

namespace ag {

enum class GameMode : int {
    Sandbox = 0,   // Teardown-style: everything unlocked, infinite money, zero grind
    Company = 1    // Demolition & Tactical Contracting Career with contracts & upgrades
};

enum class ContractType : int {
    Demolition = 0,     // Demolish target building / hit tonnage threshold
    HostageRescue = 1,  // Eliminate hostiles & extract hostages without collateral harm
    ConvoyIntercept = 2,// Destroy enemy vehicle convoy
    ArtilleryStrike = 3,// BM-21 Grad rocket barrage on target compound
    BombingRun = 4,     // B-52 strategic bombing run
    IcbmStrike = 5,     // Launch ICBM from silo onto strategic target
    TacticalRaid = 6,   // Timed hostile sweep with speed bonus
    Count
};

enum class UpgradeTrack : int {
    Explosives = 0,   // Bigger C4 blast & more charges
    Infantry = 1,     // AK-47 mag/reload, RPG-7 reload/blast, armor
    Artillery = 2,    // BM-21 fire rate, dispersion, warhead power
    Vehicles = 3,     // Humvee/SUV torque, top speed, armor
    AirWing = 4,      // Extra aircraft bombs/ammo, tougher airframe
    Company = 5,      // Reputation payout multiplier & bonus rewards
    Count
};

struct Contract {
    int id = 1;
    ContractType type = ContractType::Demolition;
    int tier = 1;                // 1..5 difficulty tier
    int baseReward = 2500;
    int bonusReward = 1000;
    int xpReward = 200;
    float targetTons = 80.0f;    // for Demolition / Artillery / Bombing / ICBM
    int enemyCount = 5;
    int hostageCount = 0;
    int convoyCount = 0;
    float parTime = 180.0f;      // seconds for speed bonus
    Vec3 targetPos{0, 8, 0};
    std::string title;
    std::string bonusDesc;
};

struct PlayerProfile {
    int money = 3500;
    int xp = 0;
    int rank = 1;                // 1..10
    int contractsCompleted = 0;
    float totalTons = 0.0f;
    int upgrades[(int)UpgradeTrack::Count] = {0, 0, 0, 0, 0, 0};   // each 0..4
    bool bm21Unlocked = false;
    bool icbmUnlocked = false;
    int bestCombo = 1;
    bool tutorialCompleted = false;   // the first-launch tutorial was finished or skipped
    bool oobeCompleted = false;       // the Windows-style first-run OOBE onboarding was completed

    bool save(const std::string& path) const;
    bool load(const std::string& path);
};

class Campaign {
public:
    void init(const std::vector<world::MissionSite>& sites, const std::string& profilePath);
    void setMode(GameMode m) { mode_ = m; }
    GameMode mode() const { return mode_; }
    bool isSandbox() const { return mode_ == GameMode::Sandbox; }

    // Contract board
    void refreshBoard(uint32_t seed);
    const std::vector<Contract>& board() const { return board_; }
    bool startContract(int boardIndex);
    void abandonContract();
    bool hasActive() const { return active_; }
    const Contract& active() const { return current_; }
    float activeTime() const { return activeTime_; }
    float activeTons() const { return activeTons_; }
    int activeKills() const { return activeKills_; }
    int activeHostagesRescued() const { return activeHostagesRescued_; }
    int activeConvoyDestroyed() const { return activeConvoyDestroyed_; }
    bool civilianHarmed() const { return civilianHarmed_; }

    // Event hooks called by Game / Vehicles / Bots / Aircraft
    void update(float dt);
    void onDemolished(float tons, const Vec3& at);
    void onEnemyKilled(bool headshot);
    void onHostageRescued();
    void onHostageKilled();
    void onConvoyDestroyed();
    void onIcbmImpact(const Vec3& at);

    // Economy & upgrades
    PlayerProfile& profile() { return profile_; }
    const PlayerProfile& profile() const { return profile_; }
    int upgradeCost(UpgradeTrack t) const;
    bool buyUpgrade(UpgradeTrack t);
    bool unlockBm21();
    bool unlockIcbm();
    bool canUseBm21() const { return isSandbox() || profile_.bm21Unlocked; }
    bool canUseIcbm() const { return isSandbox() || profile_.icbmUnlocked; }
    int upgradeLevel(UpgradeTrack t) const { return isSandbox() ? 4 : profile_.upgrades[(int)t]; }

    // Gameplay multipliers derived from upgrades (in Sandbox = max tier 4!)
    float explosiveScale() const { return 1.0f + 0.16f * upgradeLevel(UpgradeTrack::Explosives); }
    float reloadSpeedMult() const { return 1.0f + 0.18f * upgradeLevel(UpgradeTrack::Infantry); }
    float artilleryPowerMult() const { return 1.0f + 0.15f * upgradeLevel(UpgradeTrack::Artillery); }
    float vehiclePowerMult() const { return 1.0f + 0.14f * upgradeLevel(UpgradeTrack::Vehicles); }
    float payoutMult() const { return 1.0f + 0.20f * upgradeLevel(UpgradeTrack::Company); }

    // Demolition score / combo / commander radio
    float comboMult() const { return comboMult_; }
    int comboCount() const { return comboCount_; }
    float comboTimer() const { return comboTimer_; }
    const std::string& radioLine() const { return radioLine_; }
    float radioTimer() const { return radioTimer_; }
    void sayRadio(const std::string& line, float sec = 4.5f);

    static const char* contractTypeName(ContractType t);
    static const char* upgradeTrackName(UpgradeTrack t);

private:
    void completeContract();
    void awardXp(int amount);

    GameMode mode_ = GameMode::Sandbox;
    PlayerProfile profile_;
    std::string profilePath_;
    std::vector<world::MissionSite> sites_;
    std::vector<Contract> board_;
    uint32_t boardSeed_ = 0xC0FFEE1u;
    int nextId_ = 1;

    bool active_ = false;
    Contract current_;
    float activeTime_ = 0.0f;
    float activeTons_ = 0.0f;
    int activeKills_ = 0;
    int activeHostagesRescued_ = 0;
    int activeConvoyDestroyed_ = 0;
    bool civilianHarmed_ = false;

    float comboMult_ = 1.0f;
    int comboCount_ = 0;
    float comboTimer_ = 0.0f;
    std::string radioLine_;
    float radioTimer_ = 0.0f;
};

}  // namespace ag
