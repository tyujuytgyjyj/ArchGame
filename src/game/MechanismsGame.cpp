// The game's side of the interactive mechanisms: doors and the laboratory elevator are updated and drawn, the contextual [E]
// prompt is chosen and shown, sound events are played, and the developer console drives the elevator's failure tests.
#include <algorithm>
#include <cmath>
#include <sstream>

#include "core/Log.h"
#include "game/Game.h"

namespace ag {

void Game::releaseMechanisms() {
    elevator_.reset();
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

// Doors and the elevator move kinematic bodies: they are stepped with the physics (called by the fixed step, just before the
// physics step that carries the bodies to the poses set here, with that step's dt). Stepping them per rendered frame would give
// Jolt a velocity for the frame time that the next physics step then applies over its own (different) time step.
void Game::fixedStepMechanisms(float dt) {
    if (!sim_ || !doors_) return;
    const Vec3 feet = player_.feet();
    doors_->update(dt, player_.eye(), feet, 0.3f, 1.8f);
    if (elevator_) {
        elevator_->update(dt, feet);
        for (const auto& snd : elevator_->sounds) playMechSound(snd.first, snd.second);
        elevator_->sounds.clear();
    }
}

void Game::updateMechanisms(float dt) {
    if (!sim_ || !doors_) return;
    Simulation& S = *sim_;
    // the elevator lives in the laboratory tower (the laboratory is part of the Development build only)
    if (!elevator_ && activeMap_.id == "destruction_lab") {
        elevatorRetry_ -= dt;
        if (elevatorRetry_ <= 0.0f) {
            elevatorRetry_ = 2.0f;
            const world::Building* tower = ElevatorSystem::findLabTower(S.data());
            if (tower && S.voxels().regionLoadedAtVoxel((tower->aabbMin[0] + tower->aabbMax[0]) / 2, (tower->aabbMin[2] + tower->aabbMax[2]) / 2)) {
                auto e = std::make_unique<ElevatorSystem>(S.voxels(), S.physics(), S.destruction(), *doors_, scripts_.get());
                if (e->installLabTower(*tower)) elevator_ = std::move(e);
            }
        }
    }
    // the prompt: the nearest thing in reach that [E] would act on
    Prompt p;
    float best = 1e9f;
    if (state_ == GameState::Playing && myPlane_ < 0) {
        if (elevator_) {
            ElevatorSystem::Target t;
            if (elevator_->target(player_.eye(), camFwd_, t)) { p.kind = 2; p.liftKind = t.kind; p.liftFloor = t.floor; p.text = t.prompt; best = t.dist; }
        }
        DoorSystem::Target d;
        if (doors_->target(player_.eye(), camFwd_, d) && d.dist < best) { p = Prompt(); p.kind = 1; p.door = d.id; p.text = d.prompt; }
    }
    prompt_ = p;
    if (!p.text.empty()) promptShown_ = p.text;
    const float want = p.text.empty() ? 0.0f : 1.0f;
    promptAlpha_ += std::clamp(want - promptAlpha_, -dt * 6.0f, dt * 8.0f);
}

bool Game::useMechanism() {
    if (prompt_.kind == 1 && doors_) {
        std::string msg;
        const std::string snd = doors_->interact(prompt_.door, player_.feet(), msg);
        if (const Door* d = doors_->door(prompt_.door)) playMechSound(snd, d->hinge + Vec3(0, 1.0f, 0));
        if (!msg.empty() && msg != "Door opened." && msg != "Door closed.") hint(msg, 1.5f);
        return true;
    }
    if (prompt_.kind == 2 && elevator_) {
        ElevatorSystem::Target t;
        t.kind = prompt_.liftKind;
        t.floor = prompt_.liftFloor;
        std::string msg;
        const std::string snd = elevator_->use(t, msg);
        if (snd == "hatch") {
            // out through the roof hatch and up the shaft to the nearest landing
            player_.teleport(elevator_->hatchExit());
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
    if (promptAlpha_ <= 0.01f || promptShown_.empty()) return;
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    const int sm = std::max(1, (int)s - 1);
    const float a = std::clamp(promptAlpha_, 0.0f, 1.0f);
    // a key cap and the action, just under the crosshair (clear of the tool bar and the toasts at the bottom)
    const std::string key = (in_ && in_->pad.connected) ? std::string("X") : keyOf(ACT_INTERACT);   // a controller: its X button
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
    if (!elevator_) return;
    Ui& u = ui_;
    const float W = (float)u.width(), s = (float)u.scale();
    const int sm = std::max(1, (int)s - 1);
    // inside the car: the floor indicator, as the display over the door shows it
    if (elevator_->playerInCar()) {
        const std::string ind = elevator_->indicatorText();
        const float w = std::max(40 * s, u.textWidth(ind, (int)s * 2) + 16 * s);
        u.rect(std::floor((W - w) * 0.5f), 10 * s, w, 22 * s, col::alpha(ident::Bg0, 0.75f));
        u.textCentered(W * 0.5f, 13 * s, ind, col::rgba(255, 110, 40), (int)s * 2);
        u.textCentered(W * 0.5f, 34 * s, ElevatorSystem::stateName(elevator_->state()), ident::TextDim, sm);
    }
    // developer panel (Development build only): ropes, machine, safety chain
    if (!elevatorPanel_ || !devEdition()) return;
    const float x = 10 * s;
    float y = 60 * s;
    const float lh = 10 * s;
    const float pw = 230 * s;
    const auto& ropes = elevator_->ropes();
    u.identPanel(x - 4 * s, y - 4 * s, pw, (14.0f + (float)ropes.size()) * lh + 8 * s, 0.9f);
    char b[200];
    u.text(x, y, "ELEVATOR LAB  (/elevator help)", ident::AccentHi, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "state %s   floor %s   car %.2f m  %.2f m/s", ElevatorSystem::stateName(elevator_->state()), elevator_->indicatorText().c_str(), elevator_->carY(), elevator_->carSpeed());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "car %.0f kg (load %.0f)   counterweight %.0f kg   at %.2f m", elevator_->carMass(), elevator_->carLoad(), elevator_->cwMass(), elevator_->cwY());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "sheave %.0f rpm   motor %.0f N m   brake %.0f N m (%s%s)", elevator_->sheaveSpeed() * 9.549f, elevator_->motorTorque(), elevator_->brakeTorque(),
                  elevator_->brakeApplied() ? "applied" : "released", elevator_->brakeEnabled() ? "" : ", DISABLED");
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "governor %s   safety gear %s%s   power %s   motor %s   %s", elevator_->governorTripped() ? "TRIPPED" : "set", elevator_->safetyEngaged() ? "ENGAGED" : "free",
                  elevator_->safetyEnabled() ? "" : " (DISABLED)", elevator_->power() ? "on" : "OFF", elevator_->motorFailed() ? "FAILED" : "ok", elevator_->slipping() ? "ROPES SLIPPING" : "");
    u.text(x, y, b, elevator_->governorTripped() || elevator_->slipping() ? ident::Warn : ident::Text, sm, false); y += lh;
    for (size_t i = 0; i < ropes.size(); ++i) {
        const ElevatorRope& r = ropes[i];
        const float f = std::clamp(std::max(r.tCar, r.tCw) / r.breakN, 0.0f, 1.0f);
        std::snprintf(b, sizeof(b), "rope %zu  %s  car %5.1f kN  cw %5.1f kN  peak %5.1f / %4.1f kN", i + 1, r.broken ? "BROKEN" : "ok    ", r.tCar / 1000.0f, r.tCw / 1000.0f, r.peak / 1000.0f, r.breakN / 1000.0f);
        u.text(x, y, b, r.broken ? ident::Bad : ident::Text, sm, false);
        u.rect(x + 200 * s, y + 2 * s, 20 * s * f, 4 * s, f > 0.6f ? ident::Bad : ident::Accent);
        y += lh;
    }
    std::snprintf(b, sizeof(b), "fault: %s", elevator_->faultReason().empty() ? "-" : elevator_->faultReason().c_str());
    u.text(x, y, b, elevator_->faultReason().empty() ? ident::TextDim : ident::Bad, sm, false); y += lh;
    std::snprintf(b, sizeof(b), "shaft %s   rails at car %s   machine %s   peak decel %.2f g   impact %.1f m/s", elevator_->shaftDamaged() ? "DAMAGED" : "ok",
                  elevator_->railsDamagedAtCar() ? "TORN OUT" : "ok", elevator_->machineFell() ? "FELL" : "ok", elevator_->peakDecel(), elevator_->impactSpeed());
    u.text(x, y, b, ident::Text, sm, false); y += lh;
    const auto& lg = elevator_->log;
    for (size_t i = lg.size() > 5 ? lg.size() - 5 : 0; i < lg.size(); ++i) { u.text(x, y, lg[i], ident::TextMute, sm, false); y += lh; }
}

bool Game::elevatorCommand(const std::string& cmd) {
    // Development build only: the official release never exposes these as player cheats
    if (!devEdition()) return false;
    std::istringstream in(cmd);
    std::string head, a, b;
    in >> head >> a >> b;
    if (!elevator_) { hint("No elevator here: it is installed in the 20-storey tower of the Destruction Laboratory.", 3.0f); return true; }
    ElevatorSystem& e = *elevator_;
    if (a.empty() || a == "help") {
        hint("/elevator panel | goto N | place N | break N | break all | safety on/off | governor trip | brake on/off | motor fail | power off/on | "
             "load KG | counterweight KG | torque NM | door block/free | estop | reset | test ropes_one_by_one|free_fall_safety|free_fall_unprotected|motor_failure|power_loss", 8.0f);
    } else if (a == "panel") elevatorPanel_ = !elevatorPanel_;
    else if (a == "goto") e.selectFloor(std::atoi(b.c_str()));
    else if (a == "place") e.teleportCar(std::atoi(b.c_str()));   // move the car (and the counterweight, ropes) to a landing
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
