// Audio scene tests: the rules that decide what can be heard in the main menu, in the game, while
// loading and while paused. Everything is measured on real mixed sample blocks (the same Audio::mix the
// audio thread calls), not on flags.
//
//   audiotest
//
// A synthetic 220 Hz tone stands in for the menu music when the external (encrypted) music pack is not
// installed, which makes "only the music is audible in the menu" a spectral test: a pure tone has all
// of its energy at 220 Hz, wind / ocean / explosion noise leaking into the mix would not.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "audio/Audio.h"
#include "game/Game.h"

using namespace ag;

namespace {
constexpr int kBlock = 1024;
constexpr double kPi = 3.14159265358979323846;

int g_fail = 0;
void check(bool ok, const std::string& what, const std::string& detail = "") {
    std::printf("  %s: %s%s%s\n", ok ? "PASS" : "FAIL", what.c_str(), detail.empty() ? "" : "  - ", detail.c_str());
    if (!ok) ++g_fail;
}
std::string num(double v) { char b[48]; std::snprintf(b, sizeof(b), "%.5f", v); return b; }

// Mixes `seconds` of audio and returns the RMS of the LAST `tailSeconds` plus the share of that tail's
// energy that sits at `toneHz` (Goertzel on the left channel).
struct Measure { double rms = 0, toneShare = 0; };
Measure run(Audio& a, double seconds, double tailSeconds, double toneHz = 220.0) {
    const long total = (long)(seconds * Audio::kRate), tail = (long)(tailSeconds * Audio::kRate);
    std::vector<float> b(kBlock * 2);
    std::vector<double> L;
    long done = 0;
    double sumSq = 0;
    long n = 0;
    while (done < total) {
        a.mix(b.data(), kBlock);
        for (int i = 0; i < kBlock; ++i) {
            if (done + i >= total - tail) { sumSq += (double)b[i * 2] * b[i * 2] + (double)b[i * 2 + 1] * b[i * 2 + 1]; ++n; L.push_back(b[i * 2]); }
        }
        done += kBlock;
    }
    Measure m;
    m.rms = n ? std::sqrt(sumSq / (2.0 * n)) : 0.0;
    // Goertzel: energy at toneHz relative to the total energy of the left channel
    double w = 2.0 * kPi * toneHz / Audio::kRate, c = 2.0 * std::cos(w), s0 = 0, s1 = 0, s2 = 0, tot = 0;
    for (double x : L) { s0 = x + c * s1 - s2; s2 = s1; s1 = s0; tot += x * x; }
    double p = s1 * s1 + s2 * s2 - c * s1 * s2;
    m.toneShare = tot > 1e-12 ? (2.0 * p / (double)L.size()) / tot : 0.0;   // amplitude^2/2 per sample / mean power
    return m;
}
void silence(Audio& a, double seconds) { run(a, seconds, 0.01); }

// Total RMS energy (over the whole sound) of one fresh one-shot, so two scenes can be compared on
// exactly the same samples. Quiet (vol 0.1) to stay clear of the soft clipper.
double oneShotRms(Audio& a, Snd s, SndCat cat) {
    uint32_t v = a.play2D(s, 0.1f, 1.0f, cat);
    if (!v) return -1.0;
    std::vector<float> b(kBlock * 2);
    double sumSq = 0;
    long n = 0;
    for (long done = 0; done < 14L * Audio::kRate; done += kBlock) {
        a.mix(b.data(), kBlock);
        for (float x : b) sumSq += (double)x * x;
        n += kBlock * 2;
    }
    return std::sqrt(sumSq / (double)n);
}

std::vector<float> sine(double hz, double amp, double seconds) {
    std::vector<float> d((size_t)(seconds * Audio::kRate));
    for (size_t i = 0; i < d.size(); ++i) d[i] = (float)(amp * std::sin(2.0 * kPi * hz * (double)i / Audio::kRate));
    return d;
}
}  // namespace

int main() {
    std::printf("audio scene tests\n");
    Audio a;
    a.setVolumes(1.0f, 1.0f, 1.0f, 1.0f);
    a.debugInstallMusic(sine(220.0, 0.5, 1.0));   // exactly 220 whole periods in 1 s: the loop is seamless
    check(a.scene() == AudioScene::Gameplay && a.sceneAllowsWorld(), "a bare Audio (tools) keeps the old behaviour: the world is audible until a scene is set");

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[1] scene rules (the contract)\n");
    {
        AudioSceneRules m = audioSceneRules(AudioScene::MainMenu), l = audioSceneRules(AudioScene::Loading),
                        g = audioSceneRules(AudioScene::Gameplay), p = audioSceneRules(AudioScene::Paused);
        check(m.effects == 0 && m.ambience == 0 && m.ui && m.music, "MainMenu: no effects, no ambience; UI + music");
        check(l.effects == 0 && l.ambience == 0 && l.ui && !l.music, "Loading: no world, no music; UI only");
        check(g.effects == 1 && g.ambience == 1 && g.ui && !g.music, "Gameplay: whole world; UI; no menu music");
        check(p.effects == 0 && p.ambience > 0 && p.ambience < 1 && p.ui && !p.music, "Paused: effects held, ambience ducked");
        check(Game::audioSceneFor(GameState::MainMenu) == AudioScene::MainMenu &&
              Game::audioSceneFor(GameState::MapSelect) == AudioScene::MainMenu &&
              Game::audioSceneFor(GameState::Briefing) == AudioScene::MainMenu &&
              Game::audioSceneFor(GameState::Oobe) == AudioScene::MainMenu, "menu screens (incl. OOBE, map select, briefing) -> MainMenu");
        check(Game::audioSceneFor(GameState::Loading) == AudioScene::Loading &&
              Game::audioSceneFor(GameState::LoadFailed) == AudioScene::Loading, "loading screens -> Loading");
        check(Game::audioSceneFor(GameState::Playing) == AudioScene::Gameplay &&
              Game::audioSceneFor(GameState::Spawning) == AudioScene::Gameplay &&
              Game::audioSceneFor(GameState::Dead) == AudioScene::Gameplay, "Playing / Spawning / Dead -> Gameplay");
        check(Game::audioSceneFor(GameState::Paused) == AudioScene::Paused, "Paused -> Paused");
        check(Game::audioSceneFor(GameState::MainMenu, true) == AudioScene::Silent, "trailer recording -> Silent");
    }

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[2] gameplay: the world is audible\n");
    a.setMusicLevel(0.3f, false);
    a.setScene(AudioScene::Gameplay);
    uint32_t wind = a.loop(SND_WIND_LOOP, Vec3(), 0.9f, false, SndCat::Ambience);
    uint32_t ocean = a.loop(SND_OCEAN_LOOP, Vec3(), 0.9f, false, SndCat::Ambience);
    uint32_t city = a.loop(SND_CITY_LOOP, Vec3(), 0.9f, false, SndCat::Ambience);
    uint32_t fire = a.loop(SND_FIRE_LOOP, Vec3(), 0.9f, false, SndCat::Effects);
    uint32_t boom = a.play2D(SND_EXPLOSION_LARGE, 1.0f, 1.0f, SndCat::Effects);
    check(wind && ocean && city && fire && boom, "world voices are admitted in Gameplay");
    Measure game = run(a, 3.0, 1.0);
    check(game.rms > 0.01, "gameplay mix is audible", "rms " + num(game.rms));
    check(game.toneShare < 0.05, "and it is not the menu tone", "220 Hz share " + num(game.toneShare));

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[3] Gameplay -> MainMenu: only music (+ UI) may remain\n");
    a.setScene(AudioScene::MainMenu);
    Measure menu = run(a, 4.0, 1.0);
    check(menu.rms > 0.05, "menu music is audible", "rms " + num(menu.rms));
    check(menu.toneShare > 0.995, "the menu mix is the music and nothing else", "220 Hz share " + num(menu.toneShare));
    check(a.voiceActive(wind) && a.voiceActive(ocean) && a.voiceActive(city),
          "the world's loops are suspended, their handles stay valid (not left playing, not leaked)");
    check(a.musicGain() > 0.25f, "music gain at its level", num(a.musicGain()));

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[4] MainMenu refuses world sounds at the source\n");
    check(a.play(SND_EXPLOSION_LARGE, Vec3(), 1.0f) == 0, "explosion refused");
    check(a.play2D(SND_DEBRIS1, 1.0f, 1.0f, SndCat::Effects) == 0, "debris refused");
    check(a.loop(SND_WIND_LOOP, Vec3(), 1.0f, false, SndCat::Ambience) == 0, "wind loop refused");
    check(a.loop(SND_RAIN_LOOP, Vec3(), 1.0f, false, SndCat::Ambience) == 0, "rain loop refused");
    check(a.loop(SND_JET_LOOP, Vec3(), 1.0f, true, SndCat::Effects) == 0, "vehicle / aircraft engine loop refused");
    check(a.playDelayed(SND_THUNDER_CRACK, Vec3(), 1.0f, 1.0f, SndCat::Effects, 10.0f, 0.5f) == 0, "scheduled thunder refused");
    check(a.activeVoices(SndCat::Effects) + a.activeVoices(SndCat::Ambience) == 4, "only the 3 suspended ambience loops + the fire loop exist",
          "effects " + std::to_string(a.activeVoices(SndCat::Effects)) + ", ambience " + std::to_string(a.activeVoices(SndCat::Ambience)));
    Measure still = run(a, 2.0, 1.0);
    check(still.toneShare > 0.995, "still only the music after all that", "220 Hz share " + num(still.toneShare));

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[5] interface sounds work in the menu and follow their own volume / mute\n");
    {
        uint32_t c = a.play2D(SND_UI_CLICK, 1.0f);
        uint32_t h = a.play2D(SND_UI_HOVER, 1.0f);
        uint32_t n = a.play2D(SND_UI_NAV, 1.0f);
        uint32_t k = a.play2D(SND_UI_CONFIRM, 1.0f);
        uint32_t o = a.play2D(SND_UI_OPEN, 1.0f);
        check(c && h && n && k && o, "click, hover, navigate, confirm and open sounds play in the menu");
        std::vector<float> b(kBlock * 2);
        a.mix(b.data(), kBlock);
        double e = 0;
        for (float v : b) e += (double)v * v;
        check(e > 0, "they are in the mix");
        silence(a, 1.0);
        a.setUiMuted(true);
        check(a.play2D(SND_UI_CLICK, 1.0f) == 0, "UI mute refuses interface sounds");
        a.setUiMuted(false);
        check(a.play2D(SND_UI_CLICK, 1.0f) != 0, "and un-mutes");
        silence(a, 1.0);
    }

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[6] music level and mute (own bus, independent of interface sounds)\n");
    {
        a.setMusicLevel(0.3f, false);
        Measure full = run(a, 3.0, 0.5);
        a.setMusicLevel(0.15f, false);
        Measure half = run(a, 3.0, 0.5);
        check(std::fabs(half.rms / full.rms - 0.5) < 0.04, "music level 0.15 is half of 0.3", "ratio " + num(half.rms / full.rms));
        a.setMusicLevel(0.3f, true);
        Measure muted = run(a, 3.0, 0.5);
        check(muted.rms < 1e-6, "music mute silences the menu completely", "rms " + num(muted.rms));
        a.setUiMuted(false);
        check(a.play2D(SND_UI_CLICK, 1.0f) != 0, "UI sounds still work while music is muted");
        silence(a, 1.0);
        a.setMusicLevel(0.3f, false);
        run(a, 3.0, 0.1);
    }

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[7] MainMenu -> Gameplay: world returns, music fades out, no overlap\n");
    a.setScene(AudioScene::Gameplay);
    Measure back = run(a, 3.0, 1.0);
    check(back.rms > 0.01 && back.toneShare < 0.05, "suspended ambience resumes by itself", "rms " + num(back.rms) + ", tone " + num(back.toneShare));
    check(a.musicGain() < 0.001f, "menu music has faded out", num(a.musicGain()));
    check(a.activeVoices() <= 48, "voice count within the pool", std::to_string(a.activeVoices()));

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[8] Gameplay -> Paused -> Gameplay\n");
    {
        // the same ambience one-shot (rain-on-roof layer) heard in each scene
        for (uint32_t v : {wind, ocean, city, fire, boom}) a.stopVoice(v, 0.05f);
        silence(a, 1.0);
        a.setScene(AudioScene::Gameplay);
        silence(a, 1.0);
        double play = oneShotRms(a, SND_THUNDER_ROLL, SndCat::Ambience);
        a.setScene(AudioScene::Paused);
        silence(a, 1.0);
        double pause = oneShotRms(a, SND_THUNDER_ROLL, SndCat::Ambience);
        double ratio = pause / std::max(1e-9, play);
        check(play > 0 && ratio > 0.30 && ratio < 0.40, "paused ambience is ducked to 35 %", "ratio " + num(ratio));
        check(a.play(SND_EXPLOSION_SMALL, Vec3(), 1.0f) == 0, "no new effects while paused");
        check(a.play2D(SND_UI_CLICK, 1.0f) != 0, "interface sounds still work while paused");
        silence(a, 1.0);
        // an effect loop that was running when the game paused is held, not killed, and resumes
        a.setScene(AudioScene::Gameplay);
        uint32_t held = a.loop(SND_FIRE_LOOP, Vec3(), 0.5f, false, SndCat::Effects);
        silence(a, 1.0);
        a.setScene(AudioScene::Paused);
        Measure heldQuiet = run(a, 2.0, 1.0);
        check(heldQuiet.rms < 1e-6 && a.voiceActive(held), "a running effect loop is silent while paused but still owned", "rms " + num(heldQuiet.rms));
        a.setScene(AudioScene::Gameplay);
        Measure heldBack = run(a, 2.0, 1.0);
        check(heldBack.rms > 0.005, "and resumes with the game", "rms " + num(heldBack.rms));
        a.stopVoice(held, 0.05f);
        silence(a, 1.0);
        double resume = oneShotRms(a, SND_THUNDER_ROLL, SndCat::Ambience);
        check(std::fabs(resume / play - 1.0) < 0.02, "ambience level after resuming equals the level before pausing", "ratio " + num(resume / play));
    }

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[9] scheduled and in-flight sounds do not survive a trip to the menu\n");
    {
        a.setScene(AudioScene::Gameplay);
        uint32_t thunder = a.playDelayed(SND_THUNDER_CRACK, Vec3(0, 0, 0), 1.0f, 1.0f, SndCat::Effects, 10.0f, 2.0f);
        uint32_t boom2 = a.play2D(SND_EXPLOSION_LARGE, 1.0f, 1.0f, SndCat::Effects);
        check(thunder && boom2, "thunder is scheduled and a big explosion is playing");
        a.setScene(AudioScene::MainMenu);
        Measure m = run(a, 8.0, 3.0);          // thunder would have fired at 2 s, the explosion lasts 5 s
        check(m.toneShare > 0.995, "no late thunder / explosion tail in the menu", "220 Hz share " + num(m.toneShare));
    }

    // ---------------------------------------------------------------------------------------------
    std::printf("\n[10] Loading and Silent scenes\n");
    {
        a.setScene(AudioScene::Loading);
        Measure l = run(a, 4.0, 1.0);
        check(l.rms < 1e-6, "loading screen is silent (world suspended, music faded out)", "rms " + num(l.rms));
        a.setScene(AudioScene::Silent);
        check(a.loop(SND_WIND_LOOP, Vec3(), 1.0f, false, SndCat::Ambience) == 0, "Silent scene refuses the world too");
        a.setScene(AudioScene::MainMenu);
        Measure m = run(a, 3.0, 1.0);
        check(m.toneShare > 0.995 && m.rms > 0.05, "music is back on re-entering the menu", "rms " + num(m.rms));
    }

    std::printf("\n=== audiotest: %d failure(s) -> %s ===\n", g_fail, g_fail ? "FAILED" : "PASSED");
    return g_fail ? 1 : 0;
}
