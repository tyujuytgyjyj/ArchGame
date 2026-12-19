#include "game/Campaign.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ag {

bool PlayerProfile::save(const std::string& path) const {
    if (path.empty()) return false;
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(path);
    if (!f) return false;
    f << "version=1\n";
    f << "money=" << money << "\n";
    f << "xp=" << xp << "\n";
    f << "rank=" << rank << "\n";
    f << "contracts=" << contractsCompleted << "\n";
    f << "tons=" << totalTons << "\n";
    f << "bm21=" << (bm21Unlocked ? 1 : 0) << "\n";
    f << "icbm=" << (icbmUnlocked ? 1 : 0) << "\n";
    f << "best_combo=" << bestCombo << "\n";
    f << "tutorialCompleted=" << (tutorialCompleted ? 1 : 0) << "\n";
    f << "oobeCompleted=" << (oobeCompleted ? 1 : 0) << "\n";
    for (int i = 0; i < (int)UpgradeTrack::Count; ++i)
        f << "upg_" << i << "=" << upgrades[i] << "\n";
    return f.good();
}

bool PlayerProfile::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string line;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        try {
            if (k == "money") money = std::max(0, std::stoi(v));
            else if (k == "xp") xp = std::max(0, std::stoi(v));
            else if (k == "rank") rank = std::clamp(std::stoi(v), 1, 10);
            else if (k == "contracts") contractsCompleted = std::max(0, std::stoi(v));
            else if (k == "tons") totalTons = std::max(0.0f, std::stof(v));
            else if (k == "bm21") bm21Unlocked = std::stoi(v) != 0;
            else if (k == "icbm") icbmUnlocked = std::stoi(v) != 0;
            else if (k == "best_combo") bestCombo = std::max(1, std::stoi(v));
            else if (k == "tutorialCompleted") tutorialCompleted = std::stoi(v) != 0;
            else if (k == "oobeCompleted") oobeCompleted = std::stoi(v) != 0;
            else if (k.rfind("upg_", 0) == 0) {
                int idx = std::stoi(k.substr(4));
                if (idx >= 0 && idx < (int)UpgradeTrack::Count) upgrades[idx] = std::clamp(std::stoi(v), 0, 4);
            }
        } catch (...) {}
    }
    return true;
}

const char* Campaign::contractTypeName(ContractType t) {
    switch (t) {
    case ContractType::Demolition: return "Demolition";
    case ContractType::HostageRescue: return "Hostage Rescue";
    case ContractType::ConvoyIntercept: return "Convoy Intercept";
    case ContractType::ArtilleryStrike: return "BM-21 Artillery";
    case ContractType::BombingRun: return "B-52 Bombing Run";
    case ContractType::IcbmStrike: return "ICBM Silo Strike";
    case ContractType::TacticalRaid: return "Tactical Raid";
    default: return "Contract";
    }
}

const char* Campaign::upgradeTrackName(UpgradeTrack t) {
    switch (t) {
    case UpgradeTrack::Explosives: return "Explosives & C4";
    case UpgradeTrack::Infantry: return "Infantry Kit (AK/RPG)";
    case UpgradeTrack::Artillery: return "BM-21 Artillery";
    case UpgradeTrack::Vehicles: return "Vehicles & Armor";
    case UpgradeTrack::AirWing: return "Air Wing & Bombs";
    case UpgradeTrack::Company: return "Company Reputation";
    default: return "Upgrade";
    }
}

void Campaign::init(const std::vector<world::MissionSite>& sites, const std::string& profilePath) {
    sites_ = sites;
    profilePath_ = profilePath;
    profile_.load(profilePath_);
    refreshBoard(boardSeed_);
}

void Campaign::refreshBoard(uint32_t seed) {
    boardSeed_ = seed;
    board_.clear();
    uint32_t s = seed ^ (uint32_t)(profile_.rank * 2654435761u);
    auto r01 = [&]() -> float { s = s * 1664525u + 1013904223u; return ((s >> 8) & 0xFFFF) / 65535.0f; };

    static const char* districts[] = {"Downtown Core", "Coastal Strip", "Industrial Port", "North Hills", "Marina Sector", "East Boulevard"};
    for (int i = 0; i < 6; ++i) {
        Contract c;
        c.id = nextId_++;
        c.type = static_cast<ContractType>((i + (int)(r01() * 3.0f)) % (int)ContractType::Count);
        c.tier = std::clamp(1 + (profile_.rank - 1) / 2 + (i / 2), 1, 5);
        if (!sites_.empty()) {
            const auto& ms = sites_[(size_t)(r01() * (float)sites_.size()) % sites_.size()];
            c.targetPos = Vec3(ms.x, ms.y, ms.z);
        } else {
            c.targetPos = Vec3(-800.0f + r01() * 1800.0f, 8.0f, -600.0f + r01() * 1800.0f);
        }
        const char* dist = districts[(c.id + i) % 6];
        c.baseReward = (1800 + c.tier * 1100) + (c.type == ContractType::IcbmStrike ? 2500 : 0);
        c.bonusReward = (int)(c.baseReward * 0.45f);
        c.xpReward = 150 + c.tier * 85;
        c.parTime = 140.0f + c.tier * 25.0f;

        switch (c.type) {
        case ContractType::Demolition:
            c.targetTons = 45.0f + c.tier * 35.0f;
            c.enemyCount = 2 + c.tier;
            c.title = std::string("DEMOLITION: Level Structure @ ") + dist;
            c.bonusDesc = "Bonus: Chain collapse under par time";
            break;
        case ContractType::HostageRescue:
            c.enemyCount = 4 + c.tier * 2;
            c.hostageCount = 2 + (c.tier % 2);
            c.title = std::string("RESCUE: Extract Hostages @ ") + dist;
            c.bonusDesc = "Bonus: Zero hostage harm";
            break;
        case ContractType::ConvoyIntercept:
            c.enemyCount = 3 + c.tier;
            c.convoyCount = 2 + (c.tier / 2);
            c.title = std::string("CONVOY: Intercept Hostiles @ ") + dist;
            c.bonusDesc = "Bonus: Fast intercept under par time";
            break;
        case ContractType::ArtilleryStrike:
            c.targetTons = 60.0f + c.tier * 40.0f;
            c.enemyCount = 4 + c.tier;
            c.title = std::string("BM-21 BARRAGE: Flatten Depot @ ") + dist;
            c.bonusDesc = "Bonus: High combo demolition";
            break;
        case ContractType::BombingRun:
            c.targetTons = 80.0f + c.tier * 45.0f;
            c.enemyCount = 3 + c.tier;
            c.title = std::string("B-52 STRIKE: Strategic Target @ ") + dist;
            c.bonusDesc = "Bonus: Direct hit under par time";
            break;
        case ContractType::IcbmStrike:
            c.targetTons = 120.0f;
            c.enemyCount = 4;
            c.title = std::string("ICBM SILO: Strategic Strike @ ") + dist;
            c.bonusDesc = "Bonus: First-strike precision";
            break;
        case ContractType::TacticalRaid:
            c.enemyCount = 5 + c.tier * 2;
            c.parTime = 110.0f + c.tier * 15.0f;
            c.title = std::string("TIMED RAID: Clear Compound @ ") + dist;
            c.bonusDesc = "Bonus: Clear under par time";
            break;
        default: break;
        }
        board_.push_back(std::move(c));
    }
}

bool Campaign::startContract(int boardIndex) {
    if (boardIndex < 0 || boardIndex >= (int)board_.size()) return false;
    current_ = board_[boardIndex];
    active_ = true;
    activeTime_ = 0.0f;
    activeTons_ = 0.0f;
    activeKills_ = 0;
    activeHostagesRescued_ = 0;
    activeConvoyDestroyed_ = 0;
    civilianHarmed_ = false;
    sayRadio("HQ: Contract live - " + current_.title, 5.0f);
    return true;
}

void Campaign::abandonContract() {
    if (!active_) return;
    active_ = false;
    sayRadio("HQ: Contract aborted.", 3.0f);
}

void Campaign::update(float dt) {
    if (radioTimer_ > 0.0f) radioTimer_ = std::max(0.0f, radioTimer_ - dt);
    if (comboTimer_ > 0.0f) {
        comboTimer_ -= dt;
        if (comboTimer_ <= 0.0f) {
            comboTimer_ = 0.0f;
            comboCount_ = 0;
            comboMult_ = 1.0f;
        }
    }
    if (active_) activeTime_ += dt;
}

void Campaign::onDemolished(float tons, const Vec3& at) {
    if (tons <= 0.05f) return;
    profile_.totalTons += tons;
    comboCount_++;
    comboTimer_ = 6.5f;
    comboMult_ = std::min(5.0f, 1.0f + (float)comboCount_ * 0.25f);
    if (comboCount_ > profile_.bestCombo) profile_.bestCombo = comboCount_;

    if (!isSandbox()) {
        int instantCash = (int)std::round(tons * 8.0f * comboMult_ * payoutMult());
        profile_.money += instantCash;
    }
    if (tons > 25.0f) sayRadio("HQ: Massive structural collapse! Combo x" + std::to_string((int)comboMult_), 3.5f);

    if (active_) {
        float dx = at.x - current_.targetPos.x, dz = at.z - current_.targetPos.z;
        if (dx * dx + dz * dz < 160.0f * 160.0f) {
            activeTons_ += tons;
            if ((current_.type == ContractType::Demolition ||
                 current_.type == ContractType::ArtilleryStrike ||
                 current_.type == ContractType::BombingRun) &&
                activeTons_ >= current_.targetTons) {
                completeContract();
            }
        }
    }
}

void Campaign::onEnemyKilled(bool headshot) {
    comboCount_++;
    comboTimer_ = 6.5f;
    comboMult_ = std::min(5.0f, 1.0f + (float)comboCount_ * 0.25f);
    if (!isSandbox()) profile_.money += (int)std::round((headshot ? 250 : 150) * payoutMult());
    if (active_) {
        activeKills_++;
        if (current_.type == ContractType::TacticalRaid && activeKills_ >= current_.enemyCount)
            completeContract();
        else if (current_.type == ContractType::HostageRescue &&
                 activeKills_ >= current_.enemyCount &&
                 activeHostagesRescued_ >= current_.hostageCount)
            completeContract();
    }
}

void Campaign::onHostageRescued() {
    if (!active_) return;
    activeHostagesRescued_++;
    sayRadio("HQ: Hostage secured!", 3.0f);
    if (current_.type == ContractType::HostageRescue &&
        activeHostagesRescued_ >= current_.hostageCount &&
        activeKills_ >= current_.enemyCount) {
        completeContract();
    }
}

void Campaign::onHostageKilled() {
    civilianHarmed_ = true;
    if (active_ && current_.type == ContractType::HostageRescue) {
        active_ = false;
        sayRadio("HQ: Contract FAILED - hostage lost!", 5.0f);
    }
}

void Campaign::onConvoyDestroyed() {
    if (!isSandbox()) profile_.money += (int)std::round(600 * payoutMult());
    if (active_) {
        activeConvoyDestroyed_++;
        if (current_.type == ContractType::ConvoyIntercept && activeConvoyDestroyed_ >= current_.convoyCount)
            completeContract();
    }
}

void Campaign::onIcbmImpact(const Vec3& at) {
    sayRadio("HQ: Strategic ICBM impact confirmed!", 4.5f);
    if (active_ && current_.type == ContractType::IcbmStrike) {
        float dx = at.x - current_.targetPos.x, dz = at.z - current_.targetPos.z;
        if (dx * dx + dz * dz < 220.0f * 220.0f) completeContract();
    }
}

void Campaign::completeContract() {
    if (!active_) return;
    bool bonus = (!civilianHarmed_) && (activeTime_ <= current_.parTime || comboMult_ >= 2.0f);
    int pay = (int)std::round((current_.baseReward + (bonus ? current_.bonusReward : 0)) * payoutMult());
    profile_.money += pay;
    profile_.contractsCompleted++;
    awardXp(current_.xpReward + (bonus ? 100 : 0));
    active_ = false;
    profile_.save(profilePath_);
    refreshBoard(boardSeed_ + 137u);
    sayRadio("HQ: CONTRACT COMPLETE! +$" + std::to_string(pay) + (bonus ? " (BONUS!)" : ""), 5.5f);
}

void Campaign::awardXp(int amount) {
    profile_.xp += amount;
    while (profile_.rank < 10 && profile_.xp >= profile_.rank * 300) {
        profile_.xp -= profile_.rank * 300;
        profile_.rank++;
        sayRadio("HQ: PROMOTED TO COMPANY RANK " + std::to_string(profile_.rank) + "!", 5.0f);
    }
}

int Campaign::upgradeCost(UpgradeTrack t) const {
    int lv = profile_.upgrades[(int)t];
    if (lv >= 4) return 0;
    return 1200 * (lv + 1) + lv * lv * 500;
}

bool Campaign::buyUpgrade(UpgradeTrack t) {
    int idx = (int)t;
    if (idx < 0 || idx >= (int)UpgradeTrack::Count || profile_.upgrades[idx] >= 4) return false;
    int cost = upgradeCost(t);
    if (!isSandbox() && profile_.money < cost) return false;
    if (!isSandbox()) profile_.money -= cost;
    profile_.upgrades[idx]++;
    profile_.save(profilePath_);
    sayRadio(std::string("HQ: Upgraded ") + upgradeTrackName(t) + " to Tier " + std::to_string(profile_.upgrades[idx]), 3.5f);
    return true;
}

bool Campaign::unlockBm21() {
    if (profile_.bm21Unlocked) return true;
    const int cost = 4000;
    if (!isSandbox() && profile_.money < cost) return false;
    if (!isSandbox()) profile_.money -= cost;
    profile_.bm21Unlocked = true;
    profile_.save(profilePath_);
    sayRadio("HQ: BM-21 Grad 40-Tube MLRS unlocked!", 4.0f);
    return true;
}

bool Campaign::unlockIcbm() {
    if (profile_.icbmUnlocked) return true;
    const int cost = 7500;
    if (!isSandbox() && profile_.money < cost) return false;
    if (!isSandbox()) profile_.money -= cost;
    profile_.icbmUnlocked = true;
    profile_.save(profilePath_);
    sayRadio("HQ: Strategic ICBM Silo launch authority unlocked!", 4.0f);
    return true;
}

void Campaign::sayRadio(const std::string& line, float sec) {
    radioLine_ = line;
    radioTimer_ = sec;
}

}  // namespace ag
