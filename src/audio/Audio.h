// 3D audio: procedurally synthesised sound bank (explosions, material breaks,
// weapons, ambience, UI), a software mixer with distance attenuation, stereo
// panning, distance low-pass and speed-of-sound delay, and an output backend
// (waveOut on Windows, silent on other platforms).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "core/Math.h"

namespace ag {

enum Snd : int {
    SND_EXPLOSION_SMALL, SND_EXPLOSION_MEDIUM, SND_EXPLOSION_LARGE, SND_DISTANT_BOOM,
    SND_BREAK_CONCRETE, SND_BREAK_CONCRETE2, SND_BREAK_BRICK, SND_GLASS1, SND_GLASS2, SND_GLASS3,
    SND_METAL1, SND_METAL2, SND_WOOD1, SND_WOOD2, SND_SOFT, SND_COLLAPSE, SND_IMPACT_HEAVY, SND_IMPACT_LIGHT,
    SND_DEBRIS1, SND_DEBRIS2, SND_DEBRIS3,
    SND_RIFLE, SND_ROCKET_LAUNCH, SND_ROCKET_LOOP, SND_C4_PLACE, SND_C4_BEEP, SND_BALL_HIT, SND_BALL_WHOOSH,
    SND_CAR_LAUNCH, SND_HAMMER, SND_RELOAD, SND_EMPTY, SND_FIRE_LOOP, SND_FIRE_START, SND_SPLASH,
    SND_STEP1, SND_STEP2, SND_STEP3, SND_LAND,
    SND_WIND_LOOP, SND_OCEAN_LOOP, SND_CITY_LOOP,
    SND_UI_CLICK, SND_UI_HOVER, SND_UI_BACK,
    SND_PROP_LOOP, SND_JET_LOOP, SND_AB_LOOP, SND_AIRFLOW_LOOP, SND_MG_SHOT, SND_CANNON_LOOP, SND_BOMB_WHISTLE,
    SND_GRAD_LAUNCH, SND_ICBM_LAUNCH,
    SND_THUNDER_CRACK, SND_THUNDER_ROLL, SND_RAIN_LOOP, SND_RAIN_ROOF_LOOP, SND_LIGHTNING_SIZZLE,
    SND_WAVE_CRASH, SND_WATERFALL_LOOP, SND_STRUCT_CREAK, SND_STRUCT_GROAN,
    // F-16 Avionics / Betty & AN/ALR-56M RWR (loaded externally from encrypted data/audio/f16_avionics.mbsin3)
    SND_BETTY_PULL_UP, SND_BETTY_OVER_G, SND_BETTY_G_LIMIT, SND_BETTY_AOA_OVER, SND_BETTY_MAX_AOA,
    SND_BETTY_MAX_SPEED, SND_BETTY_MIN_SPEED, SND_BETTY_BINGO_FUEL, SND_BETTY_BINGO,
    SND_BETTY_GEAR_DOWN, SND_BETTY_GEAR_UP, SND_BETTY_WARNING, SND_BETTY_STALL_HORN,
    SND_RWR_SEARCH, SND_RWR_LOCK, SND_RWR_LAUNCH,
    SND_AIM9_GROWL, SND_AIM9_LOCK, SND_AIM9_LAUNCH, SND_FLARE_POP, SND_SONIC_BOOM, SND_GBU_RELEASE,
    // Interface feedback added with the UI redesign (all UI category): keyboard/controller focus move,
    // primary-action confirmation and panel open.
    SND_UI_NAV, SND_UI_CONFIRM, SND_UI_OPEN,
    SND_COUNT
};

enum class SndCat : uint8_t { Effects, Ambience, UI };

// What the player is doing right now, as far as sound is concerned. Every scene has explicit rules
// (audioSceneRules) for which layers may be heard; the mixer enforces them in two places: new
// voices of a forbidden layer are refused when they are requested, and the mix itself gates the
// layer (so a stale or late voice can never leak through).
//   Silent   - startup, trailer recording: only interface sounds
//   MainMenu - menu music + interface sounds. No world, ambience, effects, vehicles or physics sounds.
//   Loading  - interface sounds only; music fades out, world sounds are cut / suspended
//   Gameplay - the world (effects + ambience) and interface sounds; no menu music
//   Paused   - interface sounds + ducked ambience; effects are held (not killed) and resume on return
enum class AudioScene : uint8_t { Silent, MainMenu, Loading, Gameplay, Paused, Count };

struct AudioSceneRules {
    float effects;      // gate for SndCat::Effects  (0 = forbidden)
    float ambience;     // gate for SndCat::Ambience (0 = forbidden)
    bool ui;            // interface sounds allowed
    bool music;         // menu music allowed
    bool suspendWorld;  // entering the scene drops world one-shots and suspends world loops (silent, not mixed,
                        // handles stay valid); otherwise world voices are only gated
};
AudioSceneRules audioSceneRules(AudioScene s);
const char* audioSceneName(AudioScene s);

struct Sound {
    std::vector<float> data;   // mono, 44.1 kHz
    bool loop = false;
};

class Audio {
public:
    static constexpr int kRate = 44100;
    Audio();
    ~Audio();
    bool start();          // opens the output device (no-op without a backend)
    void stop();

    // Spatial one-shot. Volume 0..1+, pitch ratio. Returns a voice id (0 = not played).
    uint32_t play(Snd s, const Vec3& pos, float vol = 1.0f, float pitch = 1.0f, SndCat cat = SndCat::Effects,
                  float minDist = 4.0f);
    uint32_t play2D(Snd s, float vol = 1.0f, float pitch = 1.0f, SndCat cat = SndCat::UI);
    // Spatial one-shot that starts exactly delaySeconds from now (thunder: distance / 343 m/s);
    // no extra distance delay is added.
    uint32_t playDelayed(Snd s, const Vec3& pos, float vol, float pitch, SndCat cat, float minDist, float delaySeconds);
    // Seconds until a voice starts (0 when playing or unknown); for tests.
    float voiceDelay(uint32_t id);
    uint32_t loop(Snd s, const Vec3& pos, float vol, bool spatial, SndCat cat, float minDist = 6.0f);
    void setVoice(uint32_t id, const Vec3& pos, float vol, float pitch = 1.0f);
    void stopVoice(uint32_t id, float fadeSeconds = 0.1f);
    void setListener(const Vec3& pos, const Vec3& forward, const Vec3& up);
    void setVolumes(float master, float effects, float ambience, float ui);
    void setMuted(bool m) { muted_ = m; }

    // --- audio scenes (see AudioScene) ---------------------------------------------------------
    // Cheap to call every frame; acts only when the scene changes.
    void setScene(AudioScene s);
    AudioScene scene() const { return scene_.load(); }
    bool sceneAllowsWorld() const { AudioSceneRules r = audioSceneRules(scene_.load()); return r.effects > 0.0f || r.ambience > 0.0f; }
    // Menu music level (0..1, its own bus: independent from the interface-sound bus) and the two
    // mutes. Music is audible only in scenes whose rules allow it.
    void setMusicLevel(float level01, bool muted);
    void setUiMuted(bool muted);
    // True while a voice id is still playing (ids are never reused, so a stale id is simply false).
    bool voiceActive(uint32_t id);
    // Number of voices currently playing per category (tests / diagnostics).
    int activeVoices(SndCat cat);
    // Smoothed music gain actually being mixed (0..1) and whether music segments were loaded.
    float musicGain() const { return menuMusicGain_; }
    bool hasMenuMusic() const { return !menuMusicSegs_.empty(); }
    // Test hook: install a synthetic music loop when the real (external, encrypted) pack is absent.
    void debugInstallMusic(std::vector<float> mono44k);
    int activeVoices() const { return active_.load(); }
    bool backendRunning() const { return running_.load(); }

    // Renders interleaved stereo float frames (used by the backend; also by tests).
    void mix(float* out, int frames);

private:
    struct Voice {
        uint32_t id = 0;
        const Sound* snd = nullptr;
        double pos = 0;
        float pitch = 1, vol = 1, gl = 0, gr = 0, lp = 0, lpL = 0, lpR = 0;
        Vec3 p;
        float minDist = 4;
        bool spatial = false, loop = false;
        SndCat cat = SndCat::Effects;
        int delay = 0;          // samples before it starts (speed of sound)
        float fade = 1, fadeStep = 0;
        bool active = false;
    };
    void synthesize();
    Voice* alloc(float priority);
    void backendLoop();

    std::vector<Sound> bank_;
    std::vector<std::vector<float>> menuMusicSegs_;
    size_t menuSegIdx_ = 0;
    size_t menuSamplePos_ = 0;
    float menuMusicGain_ = 0.0f;
    float musicLevel_ = 0.3f;
    bool musicPlaying_ = false;
    bool musicMuted_ = false, uiMuted_ = false;
    // A bare Audio (tools, tests) behaves as it always did: the world is audible. Game selects the real scene
    // every frame (and Loading before its first update), so the player never hears this default.
    std::atomic<AudioScene> scene_{AudioScene::Gameplay};
    AudioSceneRules rules_{1.0f, 1.0f, true, false, false};
    float gateFx_ = 1.0f, gateAmb_ = 1.0f;       // smoothed per-layer gates applied by mix()
    bool admits(SndCat cat) const;               // caller holds mtx_
    std::vector<Voice> voices_;
    std::mutex mtx_;
    Vec3 lpos_, lfwd_{0, 0, -1}, lright_{1, 0, 0};
    float master_ = 0.8f, cat_[3] = {0.9f, 0.7f, 0.7f};
    bool muted_ = false;
    uint32_t nextId_ = 1;
    std::atomic<int> active_{0};
    std::atomic<bool> running_{false}, quit_{false};
    std::thread thread_;
    void* device_ = nullptr;
};

}  // namespace ag
