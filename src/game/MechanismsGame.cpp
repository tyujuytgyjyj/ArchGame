// The game's side of the interactive mechanisms: doors and traction elevators across ALL qualifying medium & tall buildings
// on every map are updated and drawn, the contextual [E] prompt is chosen and shown, sound events are played, and the
// developer console drives the nearest elevator's failure tests.
#include <algorithm>
#include <cmath>
#include <sstream>

#include "core/Log.h"
#include "game/Game.h"

namespace ag {

ElevatorSystem* Game::nearestElevator(const Vec3& pos) const {
    ElevatorSystem* best = nullptr;
    float bestD = 1e9f;
    for (const auto& el : elevators_) {
        if (!el) continue;
        if (el->playerInCar()) return el.get();
        const Vec3 c = el->carCentreForTest();
        const float d = length(Vec3(c.x - pos.x, 0.0f, c.z - pos.z));
        if (d < bestD) { bestD = d; best = el.get(); }
    }
    return best;
}

void Game::releaseMechanisms() {
    elevators_.clear();
    elevatorBuildingIds_.clear();
    doors_.reset();
    scripts_.reset();
    prompt_ = Prompt();
    promptAlpha_ = 0.0f;
}

void Game::playMechSound(const std::string& name, const Vec3& pos) {
    if (!audio_ || name.empty()) return;
    struct M { const char* n; Snd s; float vol, pitch; };
    static const M map[] = {
        {"door_open", SND_WOOD1, 0.45f, 1.35f},   {"door_close", SND_IMPACT_LIGHT, 0.45f, 1.45f}, {"door_locked", SND_METAL2, 0.30f, 1.75f},
        {"rollup", SND_METAL1, 0.55f, 0.55f},     {"button", SND_UI_CLICK, 0.6f, 1.0f},          {"alarm", SND_UI_BACK, 0.8f, 0.6f},
        {"lift_start", SND_METAL1, 0.35f, 0.45f}, {"lift_chime", SND_UI_CONFIRM, 0.7f, 1.25f},   {"rope_snap", SND_METAL2, 1.0f, 0.55f},
        {"governor", SND_METAL1, 0.9f, 1.6f},     {"impact", SND_IMPACT_HEAVY, 1.2f, 0.7f},
    };
    for (const M& m : map)
        if (name == m.n) { audio_->play(m.s, pos, m.vol, m.pitch, SndCat::Effects, 6.0f); return; }
}

void Game::fixedStepMechanisms(float dt) {
    if (!sim_ || !doors_) return;
    const Vec3 feet = player_.feet();
    doors_->update(dt, player_.eye(), feet, 0.3f, 1.8f);
    for (const auto& el : elevators_) {
        if (!el) continue;
        el->update(dt, feet);
        for (const auto& snd : el->sounds) playMechSound(snd.first, snd.second);
        el->sounds.clear();
    }
}

void Game::updateMechanisms(float dt) {
    if (!sim_ || !doors_) return;
    Simulation& S = *sim_;

    // Periodically scan buildings across ALL maps and install elevators in every qualifying medium/tall building
    // as soon as its voxel chunk region is loaded (capped at maxElevatorsPerMap() for rock-solid FPS).
    if ((int)elevators_.size() < ElevatorSystem::maxElevatorsPerMap()) {
        elevatorRetry_ -= dt;
        if (elevatorRetry_ <= 0.0f) {
            elevatorRetry_ = 1.5f;
            auto hasId = [&](uint32_t id) {
                return std::find(elevatorBuildingIds_.begin(), elevatorBuildingIds_.end(), id) != elevatorBuildingIds_.end();
            };

            // 1) Destruction Lab's main 20-storey tower uses its custom pre-built lift shaft A
            const world::Building* labTower = (activeMap_.id == "destruction_lab") ? ElevatorSystem::findLabTower(S.data()) : nullptr;
            if (labTower && !hasId(labTower->id) &&
                S.voxels().regionLoadedAtVoxel((labTower->aabbMin[0] + labTower->aabbMax[0]) / 2, (labTower->aabbMin[2] + labTower->aabbMax[2]) / 2)) {
                auto e = std::make_unique<ElevatorSystem>(S.voxels(), S.physics(), S.destruction(), *doors_, scripts_.get());
                if (e->installLabTower(*labTower)) {
                    elevatorBuildingIds_.push_back(labTower->id);
                    elevators_.push_back(std::move(e));
                }
            }

            // 2) Sort qualifying medium/tall buildings by floor count descending (tallest towers get elevators first)
            std::vector<const world::Building*> cands;
            for (const world::Building& b : S.data().buildings) {
                if (labTower && b.id == labTower->id) continue;
                if (hasId(b.id)) continue;
                if (!ElevatorSystem::qualifiesForElevator(b)) continue;
                cands.push_back(&b);
            }
            std::sort(cands.begin(), cands.end(), [](const world::Building* a, const world::Building* b) {
                if (a->floors != b->floors) return a->floors > b->floors;
                return (a->topY - a->baseY) > (b->topY - b->baseY);
            });

            int installedThisTick = 0;
            for (const world::Building* b : cands) {
                if ((int)elevators_.size() >= ElevatorSystem::maxElevatorsPerMap()) break;
                if (installedThisTick >= 4) break;   // spread carving smoothly across ticks
                const int mx = (b->aabbMin[0] + b->aabbMax[0]) / 2;
                const int mz = (b->aabbMin[2] + b->aabbMax[2]) / 2;
                if (!S.voxels().regionLoadedAtVoxel(mx, mz)) continue;
                auto e = std::make_unique<ElevatorSystem>(S.voxels(), S.physics(), S.destruction(), *doors_, scripts_.get());
                if (e->installBuilding(*b)) {
                    elevatorBuildingIds_.push_back(b->id);
                    elevators_.push_back(std::move(e));
                    ++installedThisTick;
                }
            }
        }
    }

    // Prompt: nearest interactable elevator or door in reach
    Prompt p;
    float best = 1e9f;
    const bool inAnyVehicle = portEntities_.isOccupied() || vehicles_.occupiedIndex() >= 0 || myPlane_ >= 0;
    if (state_ == GameState::Playing && !inAnyVehicle) {
        for (int i = 0; i < (int)elevators_.size(); ++i) {
            ElevatorSystem* el = elevators_[(size_t)i].get();
            if (!el) continue;
            const Vec3 c = el->carCentreForTest();
            if (length(Vec3(c.x - player_.eye().x, 0.0f, c.z - player_.eye().z)) > 25.0f) continue;
            ElevatorSystem::Target t;
            if (el->target(player_.eye(), camFwd_, t) && t.dist < best) {
                p = Prompt();
                p.kind = 2; p.liftIdx = i; p.liftKind = t.kind; p.liftFloor = t.floor; p.text = t.prompt;
                best = t.dist;
            }
        }
        DoorSystem::Target d;
        if (doors_->target(player_.eye(), camFwd_, d) && d.dist < best) {
            p = Prompt(); p.kind = 1; p.door = d.id; p.text = d.prompt;
            best = d.dist;
        }
        if (buildingEntities_.active()) {
            float bd = 1e9f;
            std::string btxt;
            if (buildingEntities_.target(player_.eye(), camFwd_, bd, btxt) && bd < best) {
                p = Prompt(); p.kind = 3; p.text = btxt;
                best = bd;
            }
        }
    }
    if (!portEntities_.isOccupied() && vehicles_.occupiedIndex() < 0 && myPlane_ < 0) {
        PortPrompt pp = portEntities_.updatePrompt(player_.feet(), scripts_.get());
        if (pp.visible && !pp.occupied) {
            p = Prompt();
            p.kind = 4;
            p.text = pp.action;
        }
    }
    if (inAnyVehicle) {
        prompt_ = Prompt();
        promptShown_.clear();
        promptAlpha_ = 0.0f;
    } else {
        prompt_ = p;
        if (!p.text.empty()) promptShown_ = p.text;
        const float want = p.text.empty() ? 0.0f : 1.0f;
        promptAlpha_ += std::clamp(want - promptAlpha_, -dt * 6.0f, dt * 8.0f);
    }
}

bool Game::useMechanism() {
    if (prompt_.kind == 3 && buildingEntities_.active()) {
        std::string msg;
        if (buildingEntities_.interact(player_.eye(), camFwd_, scripts_.get(), msg)) {
            hint(msg, 2.0f);
            return true;
        }
    }
    if (prompt_.kind == 1 && doors_) {
        std::string msg;
        const std::string snd = doors_->interact(prompt_.door, player_.feet(), msg);
        if (const Door* d = doors_->door(prompt_.door)) playMechSound(snd, d->hinge + Vec3(0, 1.0f, 0));
        if (!msg.empty() && msg != "Door opened." && msg != "Door closed.") hint(msg, 1.5f);
        return true;
    }
    if (prompt_.kind == 2 && prompt_.liftIdx >= 0 && prompt_.liftIdx < (int)elevators_.size()) {
        ElevatorSystem* el = elevators_[(size_t)prompt_.liftIdx].get();
        if (!el) return false;
        ElevatorSystem::Target t;
        t.kind = prompt_.liftKind;
        t.floor = prompt_.liftFloor;
        std::string msg;
        const std::string snd = el->use(t, msg);
        if (snd == "hatch") {
            player_.teleport(el->hatchExit());
            playMechSound("door_open", player_.eye());
        } else {
            playMechSound(snd, player_.eye());
        }
        if (!msg.empty()) hint(msg, t.kind == 3 ? 6.0f : 3.0f);
        return true;
    }
    return false;
}

void Game::drawInteractionPrompt() {
    if (portEntities_.isOccupied() || vehicles_.occupiedIndex() >= 0 || myPlane_ >= 0) return;
    if (promptAlpha_ <= 0.01f || promptShown_.empty()) return;
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    const int sm = std::max(1, (int)s - 1);
    const float a = std::clamp(promptAlpha_, 0.0f, 1.0f);
    const std::string key = (in_ && in_->pad.connected) ? std::string("X") : (prompt_.kind == 4 ? keyOf(ACT_ENTER_EXIT) : keyOf(ACT_INTERACT));
    const float kw = std::max(14.0f * s, u.textWidth(key, sm) + 8 * s), kh = 14 * s;
    const float tw = u.textWidth(promptShown_, (int)s);
    const float total = kw + 6 * s + tw;
    const float x = std::floor((W - total) * 0.5f), y = std::floor(H * 0.5f + 26 * s);
    u.rect(x - 6 * s, y - 4 * s, total + 12 * s, kh + 8 * s, col::alpha(ident::Bg0, 0.62f * a));
    u.rect(x, y, kw, kh, col::alpha(ident::Text, 0.92f * a));
    u.textCentered(x + kw * 0.5f, y + 2.5f * s, key, col::alpha(ident::Bg0, a), sm);
    u.text(x + kw + 6 * s, y + 2 * s, promptShown_, col::alpha(ident::Text, a), (int)s, false);
}

void Game::drawElevatorHud() {
    ElevatorSystem* el = nearestElevator(player_.eye());
    if (!el) return;
    Ui& u = ui_;
    const float W = (float)u.width(), s = (float)u.scale();
    const int sm = std::max(1, (int)s - 1);
    if (el->playerInCar()) {
        const std::string ind = el->indicatorText();
        const float w = std::max(40 * s, u.textWidth(ind, (int)s * 2) + 16 * s);
        u.rect(std::floor((W - w) * 0.5f), 10 * s, w, 22 * s, col::alpha(ident::Bg0, 0.75f));
        u.textCentered(W * 0.5f, 13 * s, ind, col::rgba(255, 110, 40), (int)s * 2);
        u.textCentered(W * 0.5f, 34 * s, ElevatorSystem::stateName(el->state()), ident::TextDim, sm);
    }
    if (!elevatorPanel_ || !devEdition()) return;
    const float x = 10 * s;
    float y = 60 * s;
    const float lh = 10 * s;
    const float pw = 230 * s;
    const auto& ropes = el->ropes();
    u.identPanel(x - 4 * s, y - 4 * s, pw, (15.0f + (float)ropes.size()) * lh + 8 * s, 0.9f);
    char b[200];
    std::snprintf(b, sizeof(b), "ELEVATOR LAB (%zu active)  (/elevator help)", elevators_.size());
    u.text(x, y, b, ident::AccentHi, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "building #%u   floors %d   state %s   floor %s", el->buildingId(), el->floors(), ElevatorSystem::stateName(el->state()), el->indicatorText().c_str());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "car %.2f m  %.2f m/s   mass %.0f kg   cw %.0f kg at %.2f m", el->carY(), el->carSpeed(), el->carMass(), el->cwMass(), el->cwY());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "sheave %.0f rpm   motor %.0f N m   brake %.0f N m (%s%s)", el->sheaveSpeed() * 9.549f, el->motorTorque(), el->brakeTorque(),
                  el->brakeApplied() ? "applied" : "released", el->brakeEnabled() ? "" : ", DISABLED");
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "governor %s   safety gear %s%s   power %s   motor %s   %s", el->governorTripped() ? "TRIPPED" : "set", el->safetyEngaged() ? "ENGAGED" : "free",
                  el->safetyEnabled() ? "" : " (DISABLED)", el->power() ? "on" : "OFF", el->motorFailed() ? "FAILED" : "ok", el->slipping() ? "ROPES SLIPPING" : "");
    u.text(x, y, b, el->governorTripped() || el->slipping() ? ident::Warn : ident::Text, sm, false); y += lh;
    for (size_t i = 0; i < ropes.size(); ++i) {
        const ElevatorRope& r = ropes[i];
        const float f = std::clamp(std::max(r.tCar, r.tCw) / r.breakN, 0.0f, 1.0f);
        std::snprintf(b, sizeof(b), "rope %zu  %s  car %5.1f kN  cw %5.1f kN  peak %5.1f / %4.1f kN", i + 1, r.broken ? "BROKEN" : "ok    ", r.tCar / 1000.0f, r.tCw / 1000.0f, r.peak / 1000.0f, r.breakN / 1000.0f);
        u.text(x, y, b, r.broken ? ident::Bad : ident::Text, sm, false);
        u.rect(x + 200 * s, y + 2 * s, 20 * s * f, 4 * s, f > 0.6f ? ident::Bad : ident::Accent);
        y += lh;
    }
    std::snprintf(b, sizeof(b), "fault: %s", el->faultReason().empty() ? "-" : el->faultReason().c_str());
    u.text(x, y, b, el->faultReason().empty() ? ident::TextDim : ident::Bad, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "shaft %s   rails at car %s   machine %s   peak decel %.2f g   impact %.1f m/s", el->shaftDamaged() ? "DAMAGED" : "ok",
                  el->railsDamagedAtCar() ? "TORN OUT" : "ok", el->machineFell() ? "FELL" : "ok", el->peakDecel(), el->impactSpeed());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    const auto& lg = el->log;
    for (size_t i = lg.size() > 5 ? lg.size() - 5 : 0; i < lg.size(); ++i) { u.text(x, y, lg[i], ident::TextMute, sm, false); y += lh; }
}

bool Game::elevatorCommand(const std::string& cmd) {
    if (!devEdition()) return false;
    std::istringstream in(cmd);
    std::string head, a, b;
    in >> head >> a >> b;
    ElevatorSystem* el = nearestElevator(player_.eye());
    if (!el) { hint("No qualifying medium/tall building elevators installed in this loaded area yet.", 3.0f); return true; }
    ElevatorSystem& e = *el;
    if (a.empty() || a == "help") {
        hint("/elevator panel | goto N | place N | break N | break all | safety on/off | governor trip | brake on/off | motor fail | power off/on | "
             "load KG | counterweight KG | torque NM | door block/free | estop | reset | test ropes_one_by_one|free_fall_safety|free_fall_unprotected|motor_failure|power_loss", 8.0f);
    } else if (a == "panel") elevatorPanel_ = !elevatorPanel_;
    else if (a == "goto") e.selectFloor(std::atoi(b.c_str()));
    else if (a == "place") e.teleportCar(std::atoi(b.c_str()));
    else if (a == "governor") e.tripGovernor();
    else if (a == "break") { if (b == "all") e.breakAll(); else e.breakRope(std::atoi(b.c_str()) - 1); }
    else if (a == "safety") e.setSafetyGear(b != "off");
    else if (a == "brake") e.setBrake(b != "off");
    else if (a == "motor") e.failMotor();
    else if (a == "power") e.setPower(b != "off");
    else if (a == "load") e.setCarLoad((float)std::atof(b.c_str()));
    else if (a == "counterweight") e.setCounterweight((float)std::atof(b.c_str()));
    else if (a == "torque") e.setMotorTorque((float)std::atof(b.c_str()));
    else if (a == "door") e.setDoorBlock(b == "block");
    else if (a == "estop") e.emergencyStop();
    else if (a == "reset") e.reset();
    else if (a == "test") { if (!e.runTest(b)) hint("No scripts loaded: the tests are in scripts/mechanism_controller.lua", 3.0f); }
    else hint("Unknown elevator command (/elevator help)", 2.5f);
    if (!e.log.empty()) hint(e.log.back(), 3.0f);
    elevatorPanel_ = elevatorPanel_ || (a != "panel" && a != "help");
    return true;
}

}  // namespace ag
