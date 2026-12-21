// The game: state machine (loading, main menu, playing, paused, settings),
// player, sandbox tools, FX routing (particles, sounds, camera shake),
// HUD and menus. Platform independent: the platform layer feeds Input and
// renders FrameData + the UI draw list.
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Constraints/TwoBodyConstraint.h>

#include "audio/Audio.h"
#include "core/Settings.h"
#include "fx/Particles.h"
#include "game/FrameData.h"
#include "game/Player.h"
#include "game/Interiors.h"
#include "game/Doors.h"
#include "game/BuildingEntities.h"
#include "game/Elevator.h"
#include "game/Script.h"
#include "game/PortEntities.h"
#include "game/Props.h"
#include "game/SandField.h"
#include "game/CoastalDebris.h"
#include "game/MeshBank.h"
#include "assets/ModelPak.h"
#include "game/Aircraft.h"
#include "game/Bots.h"
#include "game/Campaign.h"
#include "game/Objectives.h"
#include "world/MapCatalog.h"
#include "game/Vehicles.h"
#include "game/Simulation.h"
#include "game/WeatherSystem.h"
#include "ui/Input.h"
#include "ui/Ui.h"

namespace ag {

enum class GameState { Loading, LoadFailed, Oobe, MainMenu, MapSelect, Briefing, Spawning, Playing, Paused, Dead };
enum class Tool : int { Explosives, Rocket, Rifle, WreckingBall, CarLauncher, Hammer, Hose, Extinguisher, Count };

struct Charge {
    Vec3 pos, normal;       // world (static) or body-local (attached)
    uint32_t body = 0;      // voxel body id it sticks to (0 = static world)
    float size = 2.5f;
    float fuse = -1;        // >= 0 while counting down after detonation
    Vec3 lastWorld;         // last world position (kept if the body disappears)
};

struct Rocket {
    Vec3 p, v;
    float life = 0;
    uint32_t voice = 0;
};

struct Ball {
    JPH::BodyID body, anchor;
    JPH::Ref<JPH::TwoBodyConstraint> rope;
    bool attached = false;
    float ropeLength = 16.0f;
    uint32_t whooshVoice = 0;
};

struct PlatformRequests {
    bool quit = false;
    std::string screenshot;       // F12: file to write after this frame
    bool applyVideo = false;      // vsync / fullscreen / resolution scale changed
    bool captureMouse = false;    // desired mouse capture state
    std::string message;          // fatal error text for a message box
};

class Game {
public:
    Game();
    ~Game();
    // worldDir: generated city. settingsPath: settings.ini
    void start(const std::string& worldDir, const std::string& settingsPath, bool startLoader = true);
    // Development edition only: the content root for dev_only maps (e.g. "dev_maps"). The official build
    // never calls this, so the root stays empty and no development content is ever registered.
    // Must be called before start().
    void setDevContentRoot(const std::string& root) { devMapsRoot_ = root; }
    bool devEdition() const { return !devMapsRoot_.empty(); }
    void beginLoading();
    void update(float dt, Input& in, int screenW, int screenH);
    FrameData& frame() { return frame_; }
    Ui& ui() { return ui_; }
    Settings& settings() { return settings_; }
    Simulation* sim() { return state_ == GameState::Loading || state_ == GameState::LoadFailed ? nullptr : sim_.get(); }
    PlatformRequests& requests() { return req_; }
    GameState state() const { return state_; }
    void setRendererStats(const std::string& s) { rendererStats_ = s; }
    void setRenderTiming(float cpuMs, int drawCalls) { renderMs_ = cpuMs; renderDraws_ = drawCalls; }
    struct TextureStats {
        std::string tierName = "Off";
        double gpuMB = 0.0;
        bool pakLoaded = false;
        bool fallback = false;
        int filter = 0;
        bool closeUp = false;
        float fadeDist = 60.0f;
    };
    void setTextureStats(const TextureStats& ts) { texStats_ = ts; }
    // Optional graphics effects the renderer had to switch off (their shader did not compile on this PC)
    void setDisabledEffects(const std::vector<std::string>& fx) { disabledFx_ = fx; }
    void setRayTracingAvailable(bool on) { rayTracingAvail_ = on; }
    void setFps(float fps, float frameMs) { fps_ = fps; frameMs_ = frameMs; }
    Audio& audio() { return *audio_; }
    // The audio scene each game state plays (public so tests can check the whole mapping).
    static AudioScene audioSceneFor(GameState s, bool silentRecording = false);
    void saveSettings();
    float loadProgress() const { return loadProgress_; }

    // spawning / health
    struct SpawnPoint { Vec3 feet; float yaw = 0; };
    SpawnPoint airbaseSpawn() const;
    float health() const { return health_; }
    void damage(float amount, const char* cause);
    bool spawnReady() const { return state_ == GameState::Playing; }
    const std::string& deathCause() const { return deathCause_; }
    void respawn() { beginSpawn(true); }

    // test hooks (headless): fire the current tool at a point
    void debugSelectTool(Tool t) { tool_ = t; }
    void debugFire(const Vec3& from, const Vec3& dir);
    Player& player() { return player_; }
    Props& props() { return props_; }
    Interiors& interiors() { return interiors_; }
    SandField* sand() { return sand_.get(); }
    void setHours(float h) { hours_ = h; lastTodPreset_ = settings_.gameplay.timeOfDay; }
    float hours() const { return hours_; }
    // aircraft (test hooks too)
    std::vector<Plane>& planes() { return planes_; }
    const std::vector<flight::AircraftDef>& aircraftTypes() const { return acDefs_; }
    int occupiedPlane() const { return myPlane_; }
    bool enterPlane(int index);                 // the player climbs in (must be on foot)
    bool exitPlane();                           // on the ground and slow only
    // headless tests: drive the occupied plane directly (manual controls)
    struct FlightTestInput { float pitch = 0, roll = 0, yaw = 0, throttle = 0; bool fire = false, bomb = false, brake = false; int flaps = -1; int gear = -1; };
    void debugFlightInput(const FlightTestInput& t) { testFlight_ = t; testFlightOn_ = true; }
    Vec3 focusPoint() const;                    // streaming centre: the player, or the aircraft
    struct AirStats { int shots = 0, hits = 0, bombs = 0, bombHits = 0, crashes = 0; };
    const AirStats& airStats() const { return airStats_; }
    // Phase 6 accessors (and test hooks)
    Campaign& campaign() { return campaign_; }
    Vec3 flightAimDir() const { return aimDir_; }   // mouse-aim direction while flying (tests drive it)
    VehicleSystem& vehicles() { return vehicles_; }
    BotSystem& bots() { return bots_; }
    const ModelPak& modelPak() const { return modelPak_; }
    // Phase 8: Map catalog & Teardown-style objectives
    const world::MapCatalog& mapCatalog() const { return mapCatalog_; }
    const world::MapInfo& activeMap() const { return activeMap_; }
    ObjectiveManager& objectives() { return objectives_; }
    bool selectMap(const std::string& mapId, bool deployAfterLoad = false);
    WeatherSystem& weather() { return weather_; }
    float lastStrikeDistance() const { return lastStrikeDist_; }
    // Menu showcase (tests): which shot is on screen and whether vehicles are hidden.
    int menuShot() const { return menuShot_; }
    // the key currently bound to an action, for prompts ("press [J]")
    std::string keyOf(int action) const { return keyName(settings_.controls.bind[action]); }
    bool tacticalMapOpen() const { return mapOpen_; }
    Tool tool() const { return tool_; }
    bool photoModeOn() const { return photoMode_; }
    bool consoleOpen() const { return cmdOpen_; }
    int flyingPlane() const { return myPlane_; }
    void toggleFullscreen() {
        settings_.video.fullscreen = settings_.video.fullscreen ? 0 : 1;
        req_.applyVideo = true;
        saveSettings();
    }
    bool showcaseDemolitionPending() const { return demolitionDone_; }
    int showcaseBuilding() const { return demolitionBuilding_; }
    // Where a main-menu button was drawn last frame (tests click through the real menu).
    bool menuButtonCentre(const std::string& id, float& x, float& y) const {
        auto it = menuRects_.find(id);
        if (it == menuRects_.end()) return false;
        x = it->second[0] + it->second[2] * 0.5f;
        y = it->second[1] + it->second[3] * 0.5f;
        return true;
    }
    bool vehiclesHiddenForMenu() const { return hideVehicles_; }

    // ---- Phase 11: the tutorial (TutorialGame.cpp) ----
    // What the player has done (counters the curriculum's stages are validated against).
    struct TutorialSignals {
        int chargesPlaced = 0, chargeResized = 0, detonations = 0;
        int rocketsFired = 0, rocketHits = 0, rifleShots = 0, rifleHits = 0, reloads = 0;
        int ballsLaunched = 0, ballHits = 0, carsLaunched = 0, hammerHits = 0, hosePressure = 0;
        int flyToggles = 0, stormToggles = 0, consoleOpens = 0, weatherCommands = 0, objectivesToggles = 0, overlayToggles = 0;
        int planeEntered = 0, planeExited = 0;
        Vec3 lastRocketHit, lastRifleHit;
    };
    enum TutorialStage { TutMove, TutFly, TutC4, TutRocket, TutRifle, TutBall, TutCar, TutHammer, TutColumn, TutHose,
                         TutWeather, TutFlight, TutStageCount };
    void setAutoTutorial(bool on) { autoTutorial_ = on; }    // the app: run it on first launch
    void setAutoOobe(bool on) { autoOobe_ = on; }
    void setRecordShowcase(bool on) { recordShowcaseMode_ = on; if (on) autoOobe_ = false; }
    bool recordShowcaseMode() const { return recordShowcaseMode_; }
    bool recordShowcaseDone() const { return recordShowcaseDone_; }            // Windows-style first-run setup before tutorial
    void startOobe(bool enterTutorialAfter = true);
    bool oobeActive() const { return state_ == GameState::Oobe; }
    int oobeStep() const { return oobeStep_; }
    void debugSetOobeStep(int step, float timer = 2.0f) { state_ = GameState::Oobe; oobeStep_ = step; oobeTimer_ = timer; }
    void debugSetOobeMode(int mode) { oobeInputMode_ = mode; }
    void debugHoldMenuFade(float f) { menuFadeDebug_ = f; }   // UI preview tool: no 3D showcase runs headless, so keep the menu faded in
    bool startTutorial();                                     // load the proving ground, start at stage 1
    void restartTutorialStage();                              // Pause menu: restart only the current stage
    void skipTutorial();                                      // counts as done; on to the game
    bool tutorialActive() const { return tut_.active; }
    int tutorialStage() const { return tut_.stage; }          // -1 while the proving ground loads
    static const char* tutorialStageName(int stage);
    bool tutorialFinished() const { return tut_.finished; }   // the completion banner is up
    bool tutorialCompleted() const { return campaign_.profile().tutorialCompleted; }
    const TutorialSignals& tutorialSignals() const { return tutSig_; }
    Vec3 tutorialTarget() const { return tut_.target; }
    int tutorialRingsPassed() const { return tut_.ring; }
    Vec3 tutorialRing(int i) const { return i >= 0 && i < 3 ? tut_.rings[i] : Vec3(); }
    float tutorialPoolDepth() const { return tut_.poolDepth; }
    uint32_t tutorialPavilion() const { return tut_.pavilion; }
    void debugTutorialStage(int s) { if (tut_.active && sim_ && s >= 0 && s < TutStageCount) enterTutorialStage(s); }   // test hook
    // points the view at a world position (scripted moments, tests)
    void lookAt(const Vec3& p);
    void setTrailerCamera(bool on, const Vec3& pos = {}, const Vec3& fwd = {0,0,-1}, const Vec3& up = {0,1,0}, float fovDeg = 60.0f) {
        trailerCamOn_ = on; trailerCamPos_ = pos; trailerCamFwd_ = fwd; trailerCamUp_ = up; trailerCamFov_ = fovDeg;
    }
    Particles& particles() { return particles_; }

private:
    // flow
    void onLoaded();
    void enterPlaying();
    void beginSpawn(bool respawn);
    void updateSpawning(float dt);
    bool spawnAreaReady(const Vec3& feet);
    bool findSafeSpot(const Vec3& want, Vec3& out);
    bool spotClear(const Vec3& feet);
    float groundBelow(float x, float z, float fromY, bool& solidStart);
    void updateHealth(float dt);
    void die(const char* cause);
    void drawSpawnOverlay();
    void drawDeathScreen();
    void setPaused(bool p);
    // per frame
    void updatePlaying(float dt, Input& in);
    void fixedStep(float dt);
    void routeFx();
    void updateCamera(float dt);
    void updateLighting();
    void buildFrame(float interp);
    void updateAmbience(float dt);
    void updateAudioScene();
    // tools
    void useTool(bool primary, bool held, float dt);
    void placeCharge();
    void detonate();
    void updateCharges(float dt);
    void fireRocket();
    void updateRockets(float dt);
    void fireRifle();
    void hammer();
    void sprayHose(float dt);
    void sprayExtinguisher(float dt);
    void launchCar();
    void ballPrimary();
    void ballRelease();
    void updateBall(float dt);
    void clearBalls();
    struct AimHit { bool hit = false; Vec3 point, normal; uint8_t palette = 0; uint64_t body = 0; bool terrain = false; float dist = 0; };
    AimHit aim(const Vec3& from, const Vec3& dir, float maxDist, int ignorePlane = -1);
    void explodeAt(const Vec3& p, float radius, float power);
    void shake(float amount);
    void hint(const std::string& s, float seconds = 4.0f);
    // UI
    void drawHud();
    void drawDebugOverlay();
    void drawOobe();
    void drawMainMenu();
    void drawMapSelect();
    void drawBriefing();
    void drawPauseMenu();
    void drawSettings();
    void drawHqTerminal();
    void drawLoading();
    void settingsVideo(float x, float y, float w);
    void settingsAudio(float x, float y, float w);
    void settingsControls(float x, float y, float w);
    void settingsGameplay(float x, float y, float w);
    void settingsEffects(float x, float y, float w);
    void settingsDebug(float x, float y, float w);
    void settingsSicd(float x, float y, float w);
    void openSettings(bool fromPause);
    void applyPendingSettings();
    void syncVolumeSmoke();
    void onSettingsChanged(bool video);
    void uiSounds();

    Settings settings_;
    Settings pendingSettings_;
    std::string settingsPath_, worldDir_;
    std::unique_ptr<Audio> audio_;
    std::unique_ptr<Simulation> sim_;
    std::thread loader_;
    std::atomic<int> loadDone_{0};   // 0 loading, 1 ok, 2 failed
    std::atomic<float> loadProgress_{0};
    std::string loadError_;
    GameState state_ = GameState::Loading;
    bool settingsOpen_ = false;
    int settingsTab_ = 0;
    bool inSettingsFromPause_ = false;

    Player player_;
    Props props_;
    PortEntities portEntities_;
    Interiors interiors_;
    // phase 3: scripted interactive objects - real doors everywhere, the elevator of the laboratory tower, the [E] prompt
    std::unique_ptr<ScriptHost> scripts_;
    std::unique_ptr<DoorSystem> doors_;
    BuildingEntities buildingEntities_;
    bool pureDevPrefabsLoaded_ = false;
    std::vector<std::unique_ptr<ElevatorSystem>> elevators_;
    std::vector<uint32_t> elevatorBuildingIds_;
    ElevatorSystem* nearestElevator(const Vec3& pos) const;
    float elevatorRetry_ = 0.0f;
    bool elevatorPanel_ = false;          // developer panel (Development build only)
    // the contextual prompt: what [E] would do now, faded in and out
    struct Prompt { int kind = 0; uint32_t door = 0; int liftIdx = -1, liftKind = 0, liftFloor = -1; std::string text; } prompt_;
    std::string promptShown_;
    float promptAlpha_ = 0.0f;
    void updateMechanisms(float dt);       // per rendered frame: install, the prompt
    void fixedStepMechanisms(float dt);    // per physics step: doors and the elevator (kinematic bodies)
    bool useMechanism();
    void releaseMechanisms();
    void drawInteractionPrompt();
    void drawElevatorHud();
    void playMechSound(const std::string& name, const Vec3& pos);
    bool elevatorCommand(const std::string& cmd);
    Particles particles_;
    Ui ui_;
    FrameData frame_;
    PlatformRequests req_;
    Input* in_ = nullptr;
    int screenW_ = 1280, screenH_ = 720;

    // tools
    Tool tool_ = Tool::Explosives;
    bool hoseHighPressure_ = false;
    std::vector<Charge> charges_;
    std::vector<Rocket> rockets_;
    std::vector<Ball> balls_;
    float cooldown_ = 0, reload_ = 0, toolSwitchTime_ = 0;
    int rifleMag_ = 30, rockets_left_ = 4;
    bool detonating_ = false;
    float detonateTimer_ = 0;

    // camera / feel
    float trauma_ = 0, flash_ = 0, recoil_ = 0, fovPunch_ = 0, landDip_ = 0;
    float shakeTime_ = 0;
    float rumbleAmp_ = 0, rumbleLeft_ = 0, rumbleDur_ = 1;   // sustained ground rumble (collapses)
    void rumble(float amount, float seconds);
    Vec3 camPos_, camFwd_, camUp_{0, 1, 0};
    float camYawOff_ = 0, camPitchOff_ = 0;
    float menuOrbit_ = 0;
    float hours_ = 17.4f;          // time of day (0..24)
    int lastTodPreset_ = -1;
    std::unique_ptr<SandField> sand_;
    CoastalDebris coastalDebris_;
    MeshBank meshBank_;
    struct PropLight { bool has = false, always = false; Vec3 local, color; };
    std::vector<PropLight> propLights_;   // per prop template: its lamp / signal light, if any
    void buildPropLights();
    struct ScatterState { float dx = 0, dz = 0, dyaw = 0, tilt = 0, sink = 0; };
    std::unordered_map<uint32_t, ScatterState> scatterState_;   // shells / pebbles moved by the player
    bool scatterDirty_ = false;
    double scatterSaved_ = 0;
    void loadScatterState();
    void saveScatterState();
    void pressScatter(float x, float z, float dirX, float dirZ, float radius, bool kick);
    void saveWorldState();
    void saveWaterState();
    void loadWaterState();
    void executeCommand(const std::string& raw);
    void resetEntireWorld();
    bool cmdOpen_ = false;
    bool cmdJustOpened_ = false;
    std::string cmdInput_;
    double waterSaved_ = 0.0;
    std::unordered_map<uint64_t, std::vector<uint32_t>> scatterGrid_;   // 64 m cells
    // ---- aircraft (AircraftGame.cpp)
    std::vector<flight::AircraftDef> acDefs_;
    std::vector<AircraftParts> acParts_;
    std::vector<Plane> planes_;
    std::vector<Bomb> bombs_;
    std::vector<Bullet> bullets_;
    int myPlane_ = -1;
    struct FlightAvionics {
        float radarSweep = 0.0f;       // radians, oscillating [-60 deg, +60 deg]
        float radarSweepDir = 1.0f;
        float bettyGap = 0.0f;         // minimum gap between any two Betty callouts
        float cdPullUp = 0.0f, cdOverG = 0.0f, cdAoa = 0.0f, cdMaxSpd = 0.0f;
        float cdMinSpd = 0.0f, cdBingo = 0.0f, cdGear = 0.0f, cdStall = 0.0f;
        float cdRwrPing = 0.0f;
        int   lastRwrContacts = 0;
        bool  gearInit = false;
        bool  lastGearDown = true;
        // AIM-9 Sidewinder IR seeker, Flares, Supersonic state & Hangar Loadout
        bool  seekerOn = false;
        int   aim9Target = -1;
        uint32_t seekerVoice = 0;
        bool  seekerLockedTone = false;
        int   aim9Left = 4;
        int   flaresLeft = 60;
        float flareCd = 0.0f;
        float aim9Cd = 0.0f;
        bool  wasSupersonic = false;
        float sonicBoomCd = 0.0f;
        bool  loadoutOpen = false;
        int   secWeapon = 0;               // 0=AIM-9M, 1=GBU-12 (fired by Space)
        int   pylonSlot[4] = {1, 2, 2, 1}; // configured: 0=Empty, 1=AIM-9M, 2=GBU-12
        int   pylonLive[4] = {1, 2, 2, 1}; // live remaining per pylon in 3D
        int   loadoutPreset = 1;           // selected preset row in hangar matrix
        int   flarePack = 60;              // 60 or 120
    };
    FlightAvionics av_;
    struct Aim9Missile {
        Vec3 p, v;
        int plane = -1, targetPlane = -1;
        float life = 0.0f, motor = 3.2f;
    };
    struct FlareObj {
        Vec3 p, v;
        float life = 0.0f, maxLife = 3.2f, emitAccum = 0.0f;
    };
    std::vector<Aim9Missile> missiles_;
    std::vector<FlareObj> flares_;
    int airCam_ = 0;                  // 0 chase, 1 cockpit
    bool tpodOn_ = false;             // Key 8: War Thunder-style Laser Targeting Pod
    float tpodYaw_ = 0.0f, tpodPitch_ = -0.45f;
    float tpodFov_ = 28.0f;
    bool laserLocked_ = false;
    Vec3 laserTarget_;
    Vec3 aimDir_{0, 0, -1};           // mouse-aim direction (world)
    float aimYaw_ = 0, aimPitch_ = 0;
    float headYaw_ = 0, headPitch_ = 0;   // free look offsets
    Vec3 chaseUp_{0, 1, 0};
    Vec3 chaseDir_{0, 0, 1};
    Vec3 chasePos_;
    bool flightDebug_ = false;
    float gStress_ = 0, redStress_ = 0;   // blackout / redout state 0..1
    bool lastOnGround_ = true;   // the occupied aircraft's weight-on-wheels last step (lift-off detection)
    float kbPitch_ = 0, kbRoll_ = 0, kbYaw_ = 0;   // smoothed keyboard axes
    FlightTestInput testFlight_;
    bool testFlightOn_ = false;
    bool flightFire_ = false, flightBomb_ = false;
    AirStats airStats_;
    float camShakeAir_ = 0;
    void loadAircraft();
    void placeAircraft(bool all);
    flight::GroundHit aircraftGround(float x, float z, float refY) const;
    void updateFlightInput(float dt, Input& in);
    void fixedStepAircraft(float dt);
    void stepPlane(Plane& p, int index, float dt);
    void planeCollisions(Plane& p, int index, float dt);
    void destroyPlane(Plane& p, int index, const Vec3& at, const char* cause);
    void planeGuns(Plane& p, int index, float dt, bool firing);
    void dropBomb(Plane& p, int index);
    void updateBullets(float dt);
    void updateBombs(float dt);
    void launchAim9(Plane& p, int index);
    void launchFlares(Plane& p);
    void updateMissilesAndFlares(float dt);
    void applyLoadout(Plane& p);
    void updateAircraftCamera(float dt);
    void aircraftFrame();
    void aircraftAudio(float dt);
    void drawFlightHud();
    void drawFlightDebug();
    void drawPhase6Hud();
    void startContractEncounter();
    void handleIcbmKey();
    void triggerIcbmImpact(const Vec3& pos);
    void drawTacticalMap();
    void initWeaponModels();
    void emitWeaponViewModel(FrameData& f);
    void callB52BombingRun(const Vec3& target);
    void damagePlanesNear(const Vec3& p, float radius, float power);
    Vec3 ccipPoint(const Plane& p, bool& valid) const;
    bool projectToScreen(const Vec3& world, float& sx, float& sy) const;
    float flightFovDeg() const;

    bool leftFoot_ = false;
    int controlsPage_ = 0;
    std::string controlsNotice_;
    float controlsNoticeTime_ = 0;
    PlayerInput pin_;
    bool jumpQueued_ = false;
    double time_ = 0;
    float lastDt_ = 0.016f;

    // HUD state
    std::vector<std::pair<std::string, float>> hints_;
    float demolishedTons_ = 0, demolishedShown_ = 0, demolishPop_ = 0;
    float fps_ = 0, frameMs_ = 0;
    std::string rendererStats_;
    TextureStats texStats_;
    std::vector<std::string> disabledFx_;
    bool rayTracingAvail_ = false;
    bool overlay_ = false;

    // spawning
    SpawnPoint spawn_;
    int spawnPhase_ = 0;          // 0 streaming, 1 settling
    float spawnTimer_ = 0, spawnFade_ = 1.0f, settleTimer_ = 0;
    bool respawning_ = false;
    int propsAddedLast_ = 0;
    // health
    float health_ = 100, regenDelay_ = 0, drownTime_ = 0, deathTimer_ = 0, hurtFlash_ = 0, fireHurt_ = 0;
    std::string deathCause_;
    int deaths_ = 0;

    // ambience voices
    uint32_t windVoice_ = 0, oceanVoice_ = 0, cityVoice_ = 0, fireVoice_ = 0;
    float stepTimer_ = 0;
    // Phase 6: asset pak, campaign/sandbox modes, drivable vehicles, ICBM, bots, creator tools
    ModelPak modelPak_;
    bool assetsLoaded_ = false;
    Campaign campaign_;
    VehicleSystem vehicles_;
    BotSystem bots_;
    VehicleInput vin_;
    bool hqOpen_ = false;
    bool photoMode_ = false;
    bool photoShotPending_ = false;
    std::string photoShotNotice_;
    bool slowMo_ = false;
    DebugStructureInfo lastStructInfo_;
    float autoSlowMoTimer_ = 0.0f;
    Vec3 freeCamPos_{0, 15, 0};
    float freeCamYaw_ = 0.0f, freeCamPitch_ = 0.0f;
    int akMesh_ = -1, rpgMesh_ = -1, rpgWarheadMesh_ = -1, c4Mesh_ = -1, hammerMesh_ = -1, grenadeMesh_ = -1, flashMesh_ = -1;
    float rpgWarheadReload_ = 0.0f;
    float muzzleFlashTimer_ = 0.0f;
    bool mapOpen_ = false;
    int mapMode_ = 0; // 0=BM-21, 1=B-52, 2=ICBM
    float mapCenterX_ = 0.0f, mapCenterZ_ = 0.0f, mapZoom_ = 1.0f;
    bool mapHasTarget_ = false;
    Vec3 mapTarget_{0, 0, 0};

    // Phase 8: Multi-map & Objectives
    world::MapCatalog mapCatalog_;
    world::MapInfo activeMap_;
    std::string mapsRoot_ = "maps";
    std::string devMapsRoot_;   // empty = official build
    std::string saveRoot_ = "world_save";
    int selectedMapIdx_ = 0;
    bool enterAfterLoad_ = false;
    // tutorial
    struct TutorialRun {
        bool active = false, finished = false;
        bool collapsed = false;
        float collapseAnim = 0.0f; // 0 = expanded, 1 = collapsed
        int stage = -1, pendingStage = -1;
        float stageTime = 0, doneTimer = -1, bannerTimer = 0;
        Vec3 target, stageStartPos;
        TutorialSignals at;                 // the signals when the stage began
        float moved = 0, sprintTime = 0, maxAgl = 0;
        bool jumped = false, wasAirborne = false, flewHigh = false, landedAfterFly = false;
        float poolDepth = 0, poolMaxDepth = 0;
        bool poolFilled = false, wallBlown = false;
        uint32_t pavilion = 0;
        Vec3 rings[3];
        int ring = 0;
        bool tookOff = false;
        Vec3 lastPos;
    };
    TutorialRun tut_;
    TutorialSignals tutSig_;
    bool autoTutorial_ = false, autoOobe_ = false, tutorialTried_ = false;
    bool menuVideoAvailable_ = false;
    bool recordShowcaseMode_ = false, recordShowcaseDone_ = false;
    bool trailerCamOn_ = false;
    Vec3 trailerCamPos_{}, trailerCamFwd_{0, 0, -1}, trailerCamUp_{0, 1, 0};
    float trailerCamFov_ = 60.0f;
    int recordPrevShot_ = -1;
    bool recordSawShot0_ = false;
    int oobeStep_ = 0;
    int oobeInputMode_ = -1;  // -1 auto-detect (XInput), 0 Keyboard+Mouse, 1 Controller
    float oobeTimer_ = 0.0f;
    bool oobeEnterTutorial_ = true;
    std::string oobeNotice_;
    float oobeNoticeTime_ = 0.0f;
    void updateTutorial(float dt);
    void enterTutorialStage(int s);
    void drawTutorialHud();
    std::vector<std::pair<std::string, bool>> tutorialChecklist() const;
    float poolWaterDepth() const;
    ObjectiveManager objectives_;
    float objBannerTimer_ = 0.0f;
    std::string objBannerText_;
    void processObjectiveEvents();

    // ---- weather (WeatherGame.cpp)
    void updateWeather(float dt);
    void applyWeatherLighting(SceneLighting& L);
    void weatherFrame(FrameData& F);
    void weatherAudio();
    float cameraSkyOpen() const;
    WeatherSystem weather_;
    uint32_t rainVoice_ = 0, rainRoofVoice_ = 0;
    void updateWaterFx(float dt);
    uint32_t waterfallVoice_ = 0;
    float waterCrashCooldown_ = 0;
    uint64_t frameNo_ = 0;
    float skyOpen_ = 1.0f, lens_ = 0.0f, flashLight_ = 0.0f, weatherMs_ = 0.0f, lastStrikeDist_ = -1.0f;
    // ---- main menu showcase (MenuShowcase.cpp)
    Vec3 updateMenuShowcase(float dt);   // returns the streaming focus
    void endMenuShowcase();
    void buildShowcase();
    void restoreShowcaseDemolition();
    const char* menuShotName() const;
    struct ShowcaseShot {
        int kind = 0;                    // 0 storm canyon, 1 demolition, 2 coast, 3 aerial
        Vec3 from0, from1, to0, to1, focus;
        float hours = 17.0f, length = 15.0f;
        int building = -1;
    };
    std::vector<ShowcaseShot> shots_;
    int menuShot_ = -1, shotPhase_ = 2, demolitionBuilding_ = -1;
    float menuFadeDebug_ = -1.0f;
    float menuShotTime_ = 0, menuFade_ = 0.0f, strikeTimer_ = 0, demolitionTimer_ = -1;
    bool hideVehicles_ = false, showcaseActive_ = false, demolitionDone_ = false;
    float savedHours_ = -1;
    std::vector<uint8_t> vehicleTemplate_;   // prop templates that are cars / trucks / boats (hidden behind the menu)
    std::unordered_map<std::string, std::array<float, 4>> menuRects_;   // menu / pause / settings button rects as last drawn (tests click them)
    // ---- HUD / telemetry
    void drawTelemetry();
    void drawObjectivesPanel(float x, float y, float w);
    float renderMs_ = 0;
    int renderDraws_ = 0;
    float telemetryBottom_ = 0;   // lower edge of the F3 panels last frame (banners go under them)

    Rng rng_{0xA11CE};
};

const char* toolName(Tool t);

}  // namespace ag
