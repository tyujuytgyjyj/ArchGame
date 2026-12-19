// All user settings, quality presets, key bindings, and settings.ini persistence.
// Every heavy feature is a quality *setting* that scales down; nothing is removed
// on Low. The default preset is LOW and is never auto-raised.
#pragma once

#include <array>
#include <string>

namespace ag {

enum class Preset : int { Low = 0, Medium = 1, High = 2, Ultra = 3, Custom = 4 };

// Key codes are Windows virtual-key values; mouse buttons use VK_LBUTTON(1),
// VK_RBUTTON(2), VK_MBUTTON(4), XBUTTON1(5), XBUTTON2(6). Wheel = 0x100/0x101.
enum Action : int {
    ACT_FORWARD, ACT_BACK, ACT_LEFT, ACT_RIGHT, ACT_JUMP, ACT_CROUCH, ACT_SPRINT,
    ACT_FIRE, ACT_ALT_FIRE, ACT_RELOAD, ACT_DETONATE, ACT_NEXT_TOOL, ACT_PREV_TOOL,
    ACT_TOOL1, ACT_TOOL2, ACT_TOOL3, ACT_TOOL4, ACT_TOOL5, ACT_TOOL6,
    ACT_FLY, ACT_INTERACT, ACT_TIME_OF_DAY, ACT_DEBUG_OVERLAY, ACT_SCREENSHOT,
    // aircraft
    ACT_ENTER_EXIT, ACT_PITCH_UP, ACT_PITCH_DOWN, ACT_ROLL_LEFT, ACT_ROLL_RIGHT, ACT_YAW_LEFT, ACT_YAW_RIGHT,
    ACT_THROTTLE_UP, ACT_THROTTLE_DOWN, ACT_FLAPS, ACT_GEAR, ACT_AIRBRAKE, ACT_WHEEL_BRAKE, ACT_AIR_CAMERA,
    ACT_FREELOOK, ACT_TRIM_UP, ACT_TRIM_DOWN, ACT_DROP_BOMB, ACT_ENGINE, ACT_CONTROL_MODE, ACT_FLIGHT_DEBUG,
    ACT_CLEAN_VIEW,
    ACT_STORM,
    // Phase 11: every remaining hard-coded hotkey is a bindable action
    ACT_TOOL7, ACT_CONSOLE, ACT_CONSOLE_SLASH, ACT_HQ, ACT_TACTICAL_MAP, ACT_ICBM, ACT_OBJECTIVES,
    ACT_STRUCTURE_VIEW, ACT_PHOTO_MODE, ACT_SLOW_MO, ACT_HIDE_HUD, ACT_RAIN, ACT_TSUNAMI,
    ACT_VEH_FIRE_MODE, ACT_AIM_LEFT, ACT_AIM_RIGHT, ACT_AIM_UP, ACT_AIM_DOWN, ACT_FULLSCREEN,
    ACT_TOOL8,
    ACT_COUNT
};
// Where an action is live. Two actions may share a key only if their contexts never overlap.
enum ActionContext : int { CTX_FOOT = 1, CTX_VEHICLE = 2, CTX_FLIGHT = 4, CTX_ALL = 7 };
enum ActionCategory : int { CAT_MOVEMENT, CAT_TOOLS, CAT_VEHICLES, CAT_WORLD, CAT_UI, CAT_COUNT };
const char* actionName(int a);       // "Move Forward"
const char* actionId(int a);         // "forward" (ini key)
int actionContexts(int a);           // CTX_* mask
int actionCategory(int a);           // CAT_*
int actionDefaultKey(int a);
const char* categoryName(int c);     // "Movement"
const char* contextLabel(int mask);  // "On foot", "Flight", "Everywhere"...
// The first other action that uses the same key as 'a' in an overlapping context, or -1.
int bindingConflict(const std::array<int, ACT_COUNT>& bind, int a);
constexpr int kBindingLayoutVersion = 3;   // settings.ini [Controls] layout_version
const char* keyName(int vk);         // "W", "Space", "Mouse 1"
int keyFromName(const std::string& s);

struct VideoSettings {
    int preset = (int)Preset::Low;
    int renderDistance = 96;       // metres: voxel detail radius (streamed voxel chunks)
    int farDistance = 1500;        // metres: far LOD buildings / terrain draw distance
    int resolutionScale = 67;      // percent of window resolution used for the 3D scene
    int shadowQuality = 1;         // 0 off, 1 low (1 cascade 1024), 2 medium, 3 high, 4 ultra
    int waterQuality = 0;          // 0 low (Gerstner, no reflection) .. 3 ultra (FFT 256 + SSR + caustics)
    int cloudQuality = 0;          // 0 flat layer, 1 low volumetric, 2 high, 3 ultra
    int smokeQuality = 1;          // 0 classic billboard smoke, 1 Low / 2 Medium / 3 High: 3D fluid smoke (1 m / 0.75 m / 0.5 m cells), ray-marched
    int ambientOcclusion = 0;      // 0 off, 1 SSAO half-res, 2 GTAO, 3 GTAO full-res
    int rayTracing = 2;            // 0 off, 1 Low, 2 High, 3 Ultra (requires DX12 Ultimate)
    int antiAliasing = 1;          // 0 off, 1 FXAA, 2 TAA
    int bloom = 0;                 // 0 off, 1 on
    int motionBlur = 0;            // 0 off, 1 low, 2 high
    int debrisLimit = 300;         // max simultaneous debris fragments
    int destructionQuality = 0;    // 0 low .. 3 ultra (body budget, collider detail, search budget)
    int vsync = 1;
    int fpsLimit = 60;             // 0 = unlimited
    int fov = 70;                  // vertical degrees
    int showFps = 0;               // small FPS counter in the corner (F3 shows the full telemetry)
    int fullscreen = 0;
    int brightness = 50;           // 0..100
    int sandQuality = 0;           // 0 low (64 m deformation window, 12.5 cm near mesh) .. 3 ultra (192 m, 6 cm, POM 16)
    int lightQuality = 0;          // 0 low (96 clustered lights) .. 3 ultra (768)
    int teardownVfx = 1;            // 1 = dense Teardown-style volumetric fire/smoke/dust (ON by default), 0 = classic light
    int weatherQuality = 0;        // 0 low (light rain field, wet + puddles, sky reflections) .. 2 high (SSR wet reflections) .. 3 ultra
    // Phase 12: Material Detail (textured voxel surfaces & terrain)
    int textureQuality = 1;        // 0 Off, 1 Low (16px), 2 Medium (32px), 3 High (64px+norm), 4 Ultra (128px+detail)
    int textureFilter = 1;         // 0 Pixel (point magnification), 1 Smooth (bilinear/trilinear)
    int closeUpDetail = 1;         // 0 Off, 1 On (Ultra close-up detail layer only)
    int textureFadeDist = 60;      // metres where textures fade smoothly to flat palette colour (30..400)
};

struct AudioSettings {
    int master = 80, effects = 90, ambience = 70, ui = 70;  // percent
    int muteUnfocused = 1;
    // Menu music has its own bus (it used to ride on the interface volume); either layer can be muted.
    int music = 70;          // percent
    int musicMute = 0;
    int uiMute = 0;
};

struct ControlSettings {
    int sensitivity = 50;          // 1..100
    int invertY = 0;
    int toggleCrouch = 0;
    std::array<int, ACT_COUNT> bind{};
    std::string migrationNote;     // what load() changed in an older settings.ini (shown once in game)
};

struct GameplaySettings {
    int cameraShake = 100;         // percent
    int hints = 1;
    int crosshair = 1;
    int headBob = 1;
    int explosiveSize = 1;         // 0 small, 1 medium, 2 large, 3 huge
    int timeOfDay = 1;             // 0 noon, 1 golden hour, 2 sunset, 3 night
    int fireSpread = 1;
    int dayCycle = 0;              // 0 fixed time of day, 1 full day in 24 minutes
    int weather = 1;               // cloud cover: 0 clear, 1 scattered, 2 cloudy, 3 overcast
    int sandErosion = 1;           // 0 tracks are permanent, 1 wind and waves slowly erase them
    int flightRealism = 0;         // 0 arcade, 1 realistic, 2 simulator
    int flightControl = 0;         // 0 mouse aim (instructor), 1 manual (keyboard / gamepad / joystick)
    int blackout = 1;              // G-induced blackout / redout (simulator and realistic)
    int invertPitch = 0;           // manual: invert the pitch axis
    int difficulty = 1;            // 0 easy, 1 normal, 2 hard
    int autoSlowMo = 0;            // slow-motion on massive collapses & ICBM impacts (OFF by default)
    int aimAssist = 1;             // subtle aim assist on infantry bots
    int hideHud = 0;               // F9: hide HUD for screenshots / videos
    int ambientTraffic = 0;         // Experimental moving AI traffic (OFF by default)
    int bm21ReloadSec = 4;          // BM-21 Grad reload time in seconds (2..30)
    int structuralRealism = 1;      // 0 off (connectivity only), 1 low (default), 2 medium, 3 high
    int simTiming = 0;              // 0 Real-time (adaptive step up to 1/20s, default), 1 Accuracy (fixed 1/60s)
    int interiorDetail = 1;         // 0 Off, 1 Low (default), 2 Medium, 3 High
    int interiorWalls = 0;          // 0 Off (default), 1 On (runtime plaster partitions)
    int dynamicWeather = 1;         // 1 random weather cycle (clear .. thunderstorm), 0 fixed sky (Weather = cloud cover); F2 storm works in both
    int objectivesCollapsed = 0;    // objectives panel folded to its title line (J)
};

// Per-category visual effect controls (0=Off, 1=Low, 2=Normal default, 3=High).
// Off spawns zero particles / lights / screen overlays and never alters physics or damage.
struct EffectsSettings {
    int smoke = 2;                  // Smoke plumes
    int dust = 2;                   // Dust clouds & shockwave rings
    int fire = 2;                   // Fireballs & burning flames
    int sparks = 2;                 // Sparks & glowing embers
    int debris = 2;                 // Visual flying debris fragments
    int lights = 2;                 // Dynamic explosion lights
    int screen = 2;                 // Damage vignette, heat distortion, impact flashes
    int cleanView = 0;              // Master toggle: disables smoke, dust, fire & sparks at runtime
    int lensDrops = 1;              // rain drops on the camera lens when looking up in the open

    int effectiveSmoke() const  { return cleanView ? 0 : smoke; }
    int effectiveDust() const   { return cleanView ? 0 : dust; }
    int effectiveFire() const   { return cleanView ? 0 : fire; }
    int effectiveSparks() const { return cleanView ? 0 : sparks; }
    int effectiveDebris() const { return debris; }
    int effectiveLights() const { return lights; }
    int effectiveScreen() const { return screen; }
};

struct DebugSettings {
    int overlay = 0;               // F3 overlay: voxels, chunk rebuilds, bodies, frame time
    int wireframe = 0;
    int showColliders = 0;
    int godMode = 0;
    int showWheelAxes = 0;          // Draw vehicle wheel positions, radii and steer axes
    int freezePhysics = 0;
    int showChunkBounds = 0;
    int structureView = 0;          // F5: color structural elements by load utilization & show graph
};

// Derived budgets that the destruction quality setting controls.
struct DestructionBudget {
    int maxBodies;            // simultaneous dynamic voxel bodies before baking/merging
    int maxBoxesPerBody;      // collider detail per body
    int searchVoxels;         // structural-integrity search budget per event
    int maxBurning;           // simultaneous burning voxels
    float debrisSpawnScale;   // fraction of removed voxels that become flying debris
    int maxRemeshPerFrame;    // chunk mesh uploads per frame
};

// SICD (Structural Integrity & Collateral Damage System) configuration.
struct SicdSettings {
    int enabled = 1;                  // Master toggle
    int preset = 1;                   // 0 = Light, 1 = Default (SICD), 2 = Heavy, 3 = Custom
    int maxParticles = 15;            // 0..100 (0 disables SICD debris particles)
    int particleMultiplier = 10;      // 1..50 (num * multi)
    int processDistance = 75;         // 15..300 meters from player
    int groundedSearchDist = 2;       // 1..10 meters around physics event
    int groundedWeightReduction = 200;// 10..1000 (higher = less weight impact)
    int minBodyMass = 325;            // 25..2000 kg minimum body mass processed
    int minCollapseMass = 425;        // 50..5000 kg minimum mass to collapse shapes below
    int updateTimeMs = 100;           // 0..1000 ms (0 = instant, 100 = 0.1s)
    int maxCalculations = 5000;       // 200..25000 clamp per batch
    int seed = 1337;                  // deterministic setseed
    int sleepControl = 1;             // experimental sleeping debris control
    int dustUnsettling = 1;           // dust unsettling on impacts/collapses
    int collateralDamage = 1;         // blast pressure & collateral damage propagation
    int invincibleVehicles = 0;       // vehicles immune to SICD collateral damage
    int playerImpactDamage = 1;       // [PLANNED - NOT IMPLEMENTED] player impact damage from collapsing debris
    // Material damage multipliers in percent (100 = 1.0x)
    int multConcrete = 100;
    int multBrick = 100;
    int multWood = 100;
    int multMetal = 100;
    int multGlass = 100;
    int multPlaster = 100;
    int multStone = 100;
    int multFoliage = 100;
};

struct Settings {
    VideoSettings video;
    AudioSettings audio;
    ControlSettings controls;
    GameplaySettings gameplay;
    EffectsSettings effects;
    DebugSettings debug;
    SicdSettings sicd;
    SicdSettings sicdSlots[3]; // Save slots 1..3 (seeded with Light, Default, Heavy)

    Settings();
    void applySicdPreset(int p);
    void saveSicdSlot(int slot);
    void applyPreset(Preset p);               // writes all preset-controlled video fields
    void markCustomIfDiffers();               // after a manual change: preset -> Custom
    void resetBindings();
    DestructionBudget budget() const;
    bool load(const std::string& path);        // returns false if missing (defaults kept)
    bool save(const std::string& path) const;
};

const char* presetName(int p);

}  // namespace ag
