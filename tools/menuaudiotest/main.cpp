// Main-menu audio integration test: runs the REAL Game (menus, showcase, weather, destruction, audio
// mixer) headless and pumps the mixer the way the audio thread does, measuring what would actually
// reach the speakers in each screen.
//
//   menuaudiotest <worldDir>
//
// Menu music and interface sounds are muted through the settings file (ui = 0, music = 0) so that the
// only thing that can be heard in the menu is the unwanted world sound this test hunts for: the wind,
// ocean, city, rain, fire, explosion and debris layers of the simulated world behind the menu.
//
// This test only uses API that exists in the pre-redesign code too (Game, Audio::mix), so the same
// source runs against the old build to reproduce the bug and against the new build to prove the fix.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <thread>
#include <vector>

#include "core/Log.h"
#include "game/Game.h"

using namespace ag;

namespace {
constexpr int kBlock = 735;   // one 60 Hz frame of 44.1 kHz audio

struct Meter {
    double sumSq = 0;
    double peak = 0;
    long frames = 0;
    int maxVoices = 0;
    void add(const float* b, int n) {
        for (int i = 0; i < n * 2; ++i) {
            sumSq += (double)b[i] * b[i];
            peak = std::max(peak, (double)std::fabs(b[i]));
        }
        frames += n;
    }
    double rms() const { return frames ? std::sqrt(sumSq / (2.0 * frames)) : 0.0; }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: menuaudiotest <worldDir>\n"); return 2; }
    logInit("menuaudiotest.log");
    const char* settingsPath = "menuaudiotest_settings.ini";
    {
        std::ofstream f(settingsPath);
        f << "[Audio]\nmaster = 100\neffects = 100\nambience = 100\nui = 0\nmusic = 0\nmute_unfocused = 0\n";
    }
    Game g;
    g.start(argv[1], settingsPath);
    Input in;
    std::vector<float> buf(kBlock * 2);
    Meter* cur = nullptr;
    auto frame = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.update(1.0f / 60.0f, in, 1280, 720);
            in.beginFrame();
            g.audio().mix(buf.data(), kBlock);          // what the audio thread does
            if (cur) { cur->add(buf.data(), kBlock); cur->maxVoices = std::max(cur->maxVoices, g.audio().activeVoices()); }
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
    };
    auto click = [&](const char* id) {
        if (!g.menuButtonCentre(id, in.mouseX, in.mouseY)) return false;
        in.keyDown(1); frame(1); in.keyUp(1); frame(1);
        return true;
    };
    int fails = 0;
    auto check = [&](bool ok, const char* what, const std::string& detail) {
        std::printf("  %s: %s  (%s)\n", ok ? "PASS" : "FAIL", what, detail.c_str());
        if (!ok) ++fails;
    };
    auto fmt = [](const Meter& m) {
        char b[160];
        std::snprintf(b, sizeof(b), "rms %.6f, peak %.5f, voices<=%d", m.rms(), m.peak, m.maxVoices);
        return std::string(b);
    };

    double t0 = nowSeconds();
    while (g.state() == GameState::Loading && nowSeconds() - t0 < 600) frame(1);
    if (g.state() != GameState::MainMenu) { std::printf("FAILED: state %d after loading\n", (int)g.state()); return 1; }

    // ---- 1. the main menu, idle: the showcase simulates the city behind the buttons
    std::printf("\n[1] main menu after startup (10 s, music and UI sounds muted)\n");
    frame(60);                                         // settle
    Meter menu1; cur = &menu1; frame(600); cur = nullptr;
    check(menu1.rms() < 1e-5, "no world sound in the main menu", fmt(menu1));

    // ---- 2. into the game: the world must be heard
    std::printf("\n[2] Sandbox: gameplay audio comes back\n");
    if (!click("sandbox")) { std::printf("FAILED: no Sandbox button\n"); return 1; }
    t0 = nowSeconds();
    while (g.state() != GameState::Playing && nowSeconds() - t0 < 90) frame(1);
    if (g.state() != GameState::Playing) { std::printf("FAILED: did not reach Playing (state %d)\n", (int)g.state()); return 1; }
    frame(120);
    Meter play1; cur = &play1; frame(300); cur = nullptr;
    check(play1.rms() > 1e-4, "ambience is audible while playing", fmt(play1));

    // ---- 3. pause: world sound is held, nothing new starts
    std::printf("\n[3] pause\n");
    in.keyDown(27); frame(1); in.keyUp(27); frame(1);
    check(g.state() == GameState::Paused, "Esc pauses", "state " + std::to_string((int)g.state()));
    frame(60);
    Meter paused; cur = &paused; frame(120); cur = nullptr;
    check(paused.rms() < play1.rms() + 1e-9, "paused is not louder than playing", fmt(paused));

    // ---- 4. back to the main menu from the game: the sound of the world must NOT follow
    std::printf("\n[4] Pause > Main Menu: the world's sound must not follow into the menu\n");
    if (!click("p_menu")) { std::printf("FAILED: no Main Menu button in the pause menu\n"); return 1; }
    check(g.state() == GameState::MainMenu, "back in the main menu", "state " + std::to_string((int)g.state()));
    frame(120);                                        // let any fade finish
    Meter menu2; cur = &menu2; frame(600); cur = nullptr;
    check(menu2.rms() < 1e-5, "no world sound after returning to the main menu", fmt(menu2));

    // ---- 5. and into the game again
    std::printf("\n[5] Sandbox again: gameplay audio resumes\n");
    if (!click("sandbox")) { std::printf("FAILED: no Sandbox button (2)\n"); return 1; }
    t0 = nowSeconds();
    while (g.state() != GameState::Playing && nowSeconds() - t0 < 90) frame(1);
    frame(120);
    Meter play2; cur = &play2; frame(300); cur = nullptr;
    check(play2.rms() > 1e-4, "ambience is audible again", fmt(play2));

    std::printf("\n=== menuaudiotest: %d failure(s) -> %s ===\n", fails, fails ? "FAILED" : "PASSED");
    return fails ? 1 : 0;
}
