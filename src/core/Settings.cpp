#include "core/Settings.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace ag {

// One row per action: ini id, display name, category, contexts, default key.
// The default layout has no two actions on the same key in an overlapping context
// (tools/keybindtest checks this for every pair).
struct ActionDef { const char* id; const char* name; int cat; int ctx; int key; };
static const ActionDef kActions[ACT_COUNT] = {
    {"forward", "Move Forward", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 'W'},
    {"back", "Move Back", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 'S'},
    {"left", "Strafe / Steer Left", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 'A'},
    {"right", "Strafe / Steer Right", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 'D'},
    {"jump", "Jump / Fly Up / Handbrake", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 32},
    {"crouch", "Crouch / Fly Down", CAT_MOVEMENT, CTX_FOOT, 17},
    {"sprint", "Sprint / Turbo", CAT_MOVEMENT, CTX_FOOT | CTX_VEHICLE, 16},
    {"fire", "Use Tool / Fire", CAT_TOOLS, CTX_ALL, 1},
    {"alt_fire", "Alt Use (size / pressure / bombs)", CAT_TOOLS, CTX_ALL, 2},
    {"reload", "Reload", CAT_TOOLS, CTX_FOOT | CTX_VEHICLE, 'R'},
    {"detonate", "Detonate Charges", CAT_TOOLS, CTX_FOOT, 'G'},
    {"next_tool", "Next Tool", CAT_TOOLS, CTX_FOOT, 0x101},
    {"prev_tool", "Previous Tool", CAT_TOOLS, CTX_FOOT, 0x100},
    {"tool1", "Tool 1: Explosives", CAT_TOOLS, CTX_FOOT, '1'},
    {"tool2", "Tool 2: Rocket Launcher", CAT_TOOLS, CTX_FOOT, '2'},
    {"tool3", "Tool 3: Rifle", CAT_TOOLS, CTX_FOOT, '3'},
    {"tool4", "Tool 4: Wrecking Ball", CAT_TOOLS, CTX_FOOT, '4'},
    {"tool5", "Tool 5: Car Launcher", CAT_TOOLS, CTX_FOOT, '5'},
    {"tool6", "Tool 6: Hammer", CAT_TOOLS, CTX_FOOT, '6'},
    {"fly", "Toggle Fly Mode", CAT_MOVEMENT, CTX_FOOT, 'V'},
    {"interact", "Interact / Clear Charges", CAT_TOOLS, CTX_FOOT, 'E'},
    {"time_of_day", "Cycle Time of Day", CAT_WORLD, CTX_ALL, 'O'},
    {"debug_overlay", "Engineering Telemetry", CAT_UI, CTX_ALL, 114},
    {"screenshot", "Screenshot", CAT_UI, CTX_ALL, 123},
    {"enter_exit", "Enter / Exit Vehicle or Aircraft", CAT_VEHICLES, CTX_ALL, 'F'},
    {"pitch_up", "Flight: Pitch Up (nose up)", CAT_VEHICLES, CTX_FLIGHT, 40},
    {"pitch_down", "Flight: Pitch Down (nose down)", CAT_VEHICLES, CTX_FLIGHT, 38},
    {"roll_left", "Flight: Bank Left", CAT_VEHICLES, CTX_FLIGHT, 'A'},
    {"roll_right", "Flight: Bank Right", CAT_VEHICLES, CTX_FLIGHT, 'D'},
    {"yaw_left", "Flight: Yaw Left", CAT_VEHICLES, CTX_FLIGHT, 'Q'},
    {"yaw_right", "Flight: Yaw Right", CAT_VEHICLES, CTX_FLIGHT, 'E'},
    {"throttle_up", "Flight: Throttle Up", CAT_VEHICLES, CTX_FLIGHT, 'W'},
    {"throttle_down", "Flight: Throttle Down", CAT_VEHICLES, CTX_FLIGHT, 'S'},
    {"flaps", "Flight: Flaps", CAT_VEHICLES, CTX_FLIGHT, 'X'},
    {"gear", "Flight: Landing Gear", CAT_VEHICLES, CTX_FLIGHT, 'G'},
    {"airbrake", "Flight: Air Brake", CAT_VEHICLES, CTX_FLIGHT, 'H'},
    {"wheel_brake", "Flight: Wheel Brakes", CAT_VEHICLES, CTX_FLIGHT, 'B'},
    {"air_camera", "Flight: Camera (chase / cockpit)", CAT_VEHICLES, CTX_FLIGHT, 'V'},
    {"freelook", "Flight: Free Look (hold)", CAT_VEHICLES, CTX_FLIGHT, 'C'},
    {"trim_up", "Flight: Trim Nose Up", CAT_VEHICLES, CTX_FLIGHT, 33},
    {"trim_down", "Flight: Trim Nose Down", CAT_VEHICLES, CTX_FLIGHT, 34},
    {"drop_bomb", "Flight: Drop Bomb", CAT_VEHICLES, CTX_FLIGHT, 32},
    {"engine", "Flight: Engine On / Off", CAT_VEHICLES, CTX_FLIGHT, 'I'},
    {"control_mode", "Flight: Mouse Aim / Manual", CAT_VEHICLES, CTX_FLIGHT, 'M'},
    {"flight_debug", "Flight: Debug Panel", CAT_VEHICLES, CTX_FLIGHT, 115},
    {"clean_view", "Clean View (no smoke / dust / fire)", CAT_UI, CTX_ALL, 119},
    {"storm", "Thunderstorm On / Off", CAT_WORLD, CTX_ALL, 113},
    {"tool7", "Tool 7: Water Hose", CAT_TOOLS, CTX_FOOT, '7'},
    {"console", "Command Console", CAT_WORLD, CTX_ALL, 0xBF},
    {"console_slash", "Command Console (alt)", CAT_WORLD, CTX_ALL, 'T'},
    {"hq", "HQ Terminal", CAT_UI, CTX_ALL, 112},
    {"tactical_map", "Tactical Map", CAT_UI, CTX_FOOT | CTX_VEHICLE, 'M'},
    {"icbm", "ICBM Strike Map", CAT_TOOLS, CTX_FOOT | CTX_VEHICLE, 'B'},
    {"objectives", "Objectives Panel", CAT_UI, CTX_ALL, 'J'},
    {"structure_view", "Structure View", CAT_UI, CTX_ALL, 116},
    {"photo_mode", "Photo Mode", CAT_UI, CTX_ALL, 117},
    {"slow_mo", "Slow Motion", CAT_UI, CTX_ALL, 118},
    {"hide_hud", "Hide HUD", CAT_UI, CTX_ALL, 120},
    {"rain", "Rain: Off / Light / Heavy", CAT_WORLD, CTX_ALL, 121},
    {"tsunami", "Tsunami Wave (Disabled)", CAT_WORLD, CTX_ALL, 0},
    {"veh_fire_mode", "Vehicle: Fire Mode", CAT_VEHICLES, CTX_VEHICLE, 'V'},
    {"aim_left", "Vehicle: Aim Left", CAT_VEHICLES, CTX_VEHICLE, 37},
    {"aim_right", "Vehicle: Aim Right", CAT_VEHICLES, CTX_VEHICLE, 39},
    {"aim_up", "Vehicle: Aim Up", CAT_VEHICLES, CTX_VEHICLE, 38},
    {"aim_down", "Vehicle: Aim Down", CAT_VEHICLES, CTX_VEHICLE, 40},
    {"fullscreen", "Fullscreen On / Off (also Alt+Enter)", CAT_UI, CTX_ALL, 122},
    {"tool8", "Tool 8: Fire Extinguisher", CAT_TOOLS, CTX_FOOT, '8'},
};

// Defaults before layout version 2 for the actions whose default key changed. A binding still on
// its old default is moved to the new one; a binding the player chose is kept.
struct OldDefault { int action; int key; };
static const OldDefault kLayout1[] = {
    {ACT_PITCH_UP, 'S'}, {ACT_PITCH_DOWN, 'W'}, {ACT_THROTTLE_UP, 16}, {ACT_THROTTLE_DOWN, 17},
    {ACT_TRIM_UP, 40}, {ACT_TRIM_DOWN, 38},
};

const char* actionName(int a) { return (a >= 0 && a < ACT_COUNT) ? kActions[a].name : "?"; }
const char* actionId(int a) { return (a >= 0 && a < ACT_COUNT) ? kActions[a].id : "?"; }
int actionContexts(int a) { return (a >= 0 && a < ACT_COUNT) ? kActions[a].ctx : 0; }
int actionCategory(int a) { return (a >= 0 && a < ACT_COUNT) ? kActions[a].cat : 0; }
int actionDefaultKey(int a) { return (a >= 0 && a < ACT_COUNT) ? kActions[a].key : 0; }
const char* categoryName(int c) {
    static const char* n[CAT_COUNT] = {"Movement", "Tools", "Vehicles & Flight", "World & Weather", "UI & Camera"};
    return (c >= 0 && c < CAT_COUNT) ? n[c] : "?";
}
const char* contextLabel(int m) {
    switch (m) {
    case CTX_ALL: return "everywhere";
    case CTX_FOOT: return "on foot";
    case CTX_VEHICLE: return "driving";
    case CTX_FLIGHT: return "flying";
    case CTX_FOOT | CTX_VEHICLE: return "on foot / driving";
    case CTX_FOOT | CTX_FLIGHT: return "on foot / flying";
    case CTX_VEHICLE | CTX_FLIGHT: return "driving / flying";
    default: return "-";
    }
}
int bindingConflict(const std::array<int, ACT_COUNT>& bind, int a) {
    if (a < 0 || a >= ACT_COUNT || bind[a] == 0) return -1;
    for (int o = 0; o < ACT_COUNT; ++o)
        if (o != a && bind[o] == bind[a] && (kActions[o].ctx & kActions[a].ctx)) return o;
    return -1;
}

struct KeyName { int vk; const char* name; };
static const KeyName kKeys[] = {
    {1, "Mouse 1"}, {2, "Mouse 2"}, {4, "Mouse 3"}, {5, "Mouse 4"}, {6, "Mouse 5"},
    {0x100, "Wheel Up"}, {0x101, "Wheel Down"},
    {8, "Backspace"}, {9, "Tab"}, {13, "Enter"}, {16, "Shift"}, {17, "Ctrl"}, {18, "Alt"}, {19, "Pause"},
    {20, "Caps Lock"}, {27, "Esc"}, {32, "Space"}, {33, "Page Up"}, {34, "Page Down"}, {35, "End"},
    {36, "Home"}, {37, "Left"}, {38, "Up"}, {39, "Right"}, {40, "Down"}, {45, "Insert"}, {46, "Delete"},
    {96, "Num 0"}, {97, "Num 1"}, {98, "Num 2"}, {99, "Num 3"}, {100, "Num 4"}, {101, "Num 5"},
    {102, "Num 6"}, {103, "Num 7"}, {104, "Num 8"}, {105, "Num 9"},
    {106, "Num *"}, {107, "Num +"}, {109, "Num -"}, {110, "Num ."}, {111, "Num /"},
    {112, "F1"}, {113, "F2"}, {114, "F3"}, {115, "F4"}, {116, "F5"}, {117, "F6"}, {118, "F7"},
    {119, "F8"}, {120, "F9"}, {121, "F10"}, {122, "F11"}, {123, "F12"},
    {160, "Left Shift"}, {161, "Right Shift"}, {162, "Left Ctrl"}, {163, "Right Ctrl"},
    {186, ";"}, {187, "="}, {188, ","}, {189, "-"}, {190, "."}, {191, "/"}, {192, "`"},
    {219, "["}, {220, "\\"}, {221, "]"}, {222, "'"},
};

const char* keyName(int vk) {
    static char buf[8][8];
    static int slot = 0;
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        char* b = buf[slot++ & 7];
        b[0] = (char)vk;
        b[1] = 0;
        return b;
    }
    for (const auto& k : kKeys)
        if (k.vk == vk) return k.name;
    if (vk == 0) return "(none)";
    char* b = buf[slot++ & 7];
    std::snprintf(b, 8, "#%d", vk);
    return b;
}

int keyFromName(const std::string& s) {
    if (s.size() == 1 && ((s[0] >= '0' && s[0] <= '9') || (s[0] >= 'A' && s[0] <= 'Z'))) return s[0];
    for (const auto& k : kKeys)
        if (s == k.name) return k.vk;
    if (!s.empty() && s[0] == '#') return std::atoi(s.c_str() + 1);
    return 0;
}

const char* presetName(int p) {
    static const char* n[] = {"Low", "Medium", "High", "Ultra", "Custom"};
    return (p >= 0 && p <= 4) ? n[p] : "?";
}

Settings::Settings() {
    resetBindings();
    applyPreset(Preset::Low);
    for (int i = 0; i < 3; ++i) {
        sicdSlots[i] = SicdSettings{};
        sicdSlots[i].maxCalculations = 0;
    }
    applySicdPreset(3); // SICD Default values
}

void Settings::resetBindings() {
    for (int a = 0; a < ACT_COUNT; ++a) controls.bind[a] = kActions[a].key;
}

// Preset table. Each column is Low / Medium / High / Ultra.
struct PresetRow { int renderDistance, farDistance, resScale, shadow, water, cloud, smoke, ao, aa, bloom, motionBlur, debris, destruction, sand, lights, weather, texQ, texF, texFade; };
static const PresetRow kPresets[4] = {
    {96, 1500, 67, 1, 0, 0, 1, 0, 1, 0, 0, 300, 0, 3, 0, 0, 1, 1, 60},
    {144, 2800, 85, 2, 1, 1, 2, 1, 1, 1, 0, 900, 1, 3, 1, 1, 2, 1, 90},
    {176, 4000, 100, 3, 2, 2, 2, 2, 2, 1, 1, 2000, 2, 3, 2, 2, 3, 1, 120},
    {256, 6000, 100, 4, 3, 3, 3, 3, 2, 1, 2, 4000, 3, 3, 3, 3, 4, 1, 180},
};

void Settings::applyPreset(Preset p) {
    if (p == Preset::Custom) { video.preset = (int)Preset::Custom; return; }
    const PresetRow& r = kPresets[(int)p];
    video.preset = (int)p;
    video.renderDistance = r.renderDistance;
    video.farDistance = r.farDistance;
    video.resolutionScale = r.resScale;
    video.shadowQuality = r.shadow;
    video.waterQuality = r.water;
    video.cloudQuality = r.cloud;
    video.smokeQuality = r.smoke;
    video.ambientOcclusion = r.ao;
    video.antiAliasing = r.aa;
    video.bloom = r.bloom;
    video.motionBlur = r.motionBlur;
    video.debrisLimit = r.debris;
    video.destructionQuality = r.destruction;
    video.sandQuality = r.sand;
    video.lightQuality = r.lights;
    video.weatherQuality = r.weather;
    video.textureQuality = r.texQ;
    video.textureFilter = r.texF;
    video.textureFadeDist = r.texFade;
    gameplay.interiorDetail = (p == Preset::Low) ? 1 : (p == Preset::Medium ? 2 : 3);
}

void Settings::markCustomIfDiffers() {
    for (int i = 0; i < 4; ++i) {
        const PresetRow& r = kPresets[i];
        const VideoSettings& v = video;
        if (v.renderDistance == r.renderDistance && v.farDistance == r.farDistance && v.resolutionScale == r.resScale &&
            v.shadowQuality == r.shadow && v.waterQuality == r.water && v.cloudQuality == r.cloud && v.smokeQuality == r.smoke &&
            v.ambientOcclusion == r.ao && v.antiAliasing == r.aa && v.bloom == r.bloom && v.motionBlur == r.motionBlur &&
            v.debrisLimit == r.debris && v.destructionQuality == r.destruction && v.sandQuality == r.sand &&
            v.lightQuality == r.lights && v.weatherQuality == r.weather && v.textureQuality == r.texQ) {
            video.preset = i;
            return;
        }
    }
    video.preset = (int)Preset::Custom;
}


void Settings::applySicdPreset(int p) {
    struct SicdPresetRow {
        int maxP, pMult, procDist, gSearch, gWeight, minBody, minCol, updMs, maxCalc;
    };
    static const SicdPresetRow kSicd[3] = {
        {8,   6,  50, 1, 350, 500, 650, 150, 2000}, // 0: Light
        {15, 10,  75, 2, 200, 325, 425, 100, 5000}, // 1: Default (SICD)
        {30, 15, 120, 3, 120, 180, 260,  50, 12000},// 2: Heavy
    };
    if (p >= 0 && p <= 2) {
        if (sicdSlots[p].maxCalculations > 0) {
            sicd = sicdSlots[p];
            sicd.preset = p;
            return;
        }
        // Empty slot: keep current values and mark slot selected
        sicd.preset = p;
        return;
    }
    const auto& r = kSicd[1]; // Default SICD values
    sicd.preset = p;
    sicd.maxParticles = r.maxP;
    sicd.particleMultiplier = r.pMult;
    sicd.processDistance = r.procDist;
    sicd.groundedSearchDist = r.gSearch;
    sicd.groundedWeightReduction = r.gWeight;
    sicd.minBodyMass = r.minBody;
    sicd.minCollapseMass = r.minCol;
    sicd.updateTimeMs = r.updMs;
    sicd.maxCalculations = r.maxCalc;
}

void Settings::saveSicdSlot(int slot) {
    if (slot < 0 || slot > 2) return;
    sicdSlots[slot] = sicd;
    sicdSlots[slot].preset = slot;
    sicd.preset = slot;
}

DestructionBudget Settings::budget() const {
    static const DestructionBudget t[4] = {
        {40, 48, 350000, 400, 0.18f, 6},
        {90, 96, 900000, 1200, 0.30f, 12},
        {180, 192, 2500000, 3000, 0.45f, 24},
        {360, 384, 6000000, 8000, 0.60f, 48},
    };
    int q = video.destructionQuality < 0 ? 0 : (video.destructionQuality > 3 ? 3 : video.destructionQuality);
    return t[q];
}

// ------------------------------------------------------------- ini file --
namespace {
struct Field { const char* section; const char* key; int* ptr; int lo, hi; };
}

static std::vector<Field> fieldsOf(Settings& s) {
    VideoSettings& v = s.video;
    AudioSettings& a = s.audio;
    ControlSettings& c = s.controls;
    GameplaySettings& g = s.gameplay;
    EffectsSettings& e = s.effects;
    DebugSettings& d = s.debug;
    SicdSettings& scd = s.sicd;
    return {
        {"Video", "preset", &v.preset, 0, 4}, {"Video", "render_distance", &v.renderDistance, 32, 512},
        {"Video", "far_distance", &v.farDistance, 500, 8000}, {"Video", "resolution_scale", &v.resolutionScale, 25, 100},
        {"Video", "shadow_quality", &v.shadowQuality, 0, 4}, {"Video", "water_quality", &v.waterQuality, 0, 3},
        {"Video", "cloud_quality", &v.cloudQuality, 0, 3}, {"Video", "smoke_quality", &v.smokeQuality, 0, 3}, {"Video", "sand_quality", &v.sandQuality, 0, 3},
        {"Video", "light_quality", &v.lightQuality, 0, 3}, {"Video", "weather_quality", &v.weatherQuality, 0, 3},
        {"Video", "ambient_occlusion", &v.ambientOcclusion, 0, 3},
        {"Video", "ray_tracing", &v.rayTracing, 0, 3},
        {"Video", "anti_aliasing", &v.antiAliasing, 0, 2}, {"Video", "bloom", &v.bloom, 0, 1},
        {"Video", "motion_blur", &v.motionBlur, 0, 2}, {"Video", "debris_limit", &v.debrisLimit, 50, 10000},
        {"Video", "destruction_quality", &v.destructionQuality, 0, 3}, {"Video", "vsync", &v.vsync, 0, 1},
        {"Video", "fps_limit", &v.fpsLimit, 0, 360}, {"Video", "fov", &v.fov, 50, 110},
        {"Video", "show_fps", &v.showFps, 0, 1}, {"Video", "fullscreen", &v.fullscreen, 0, 1},
        {"Video", "brightness", &v.brightness, 0, 100},
        {"Video", "texture_quality", &v.textureQuality, 0, 4},
        {"Video", "texture_filter", &v.textureFilter, 0, 1},
        {"Video", "closeup_detail", &v.closeUpDetail, 0, 1},
        {"Video", "texture_fade_dist", &v.textureFadeDist, 30, 400},
        {"Audio", "master", &a.master, 0, 100}, {"Audio", "effects", &a.effects, 0, 100},
        {"Audio", "ambience", &a.ambience, 0, 100}, {"Audio", "ui", &a.ui, 0, 100},
        {"Audio", "mute_unfocused", &a.muteUnfocused, 0, 1},
        {"Audio", "music", &a.music, 0, 100}, {"Audio", "music_mute", &a.musicMute, 0, 1},
        {"Audio", "ui_mute", &a.uiMute, 0, 1},
        {"Controls", "sensitivity", &c.sensitivity, 1, 100}, {"Controls", "invert_y", &c.invertY, 0, 1},
        {"Controls", "toggle_crouch", &c.toggleCrouch, 0, 1},
        {"Gameplay", "camera_shake", &g.cameraShake, 0, 150}, {"Gameplay", "hints", &g.hints, 0, 1},
        {"Gameplay", "crosshair", &g.crosshair, 0, 1}, {"Gameplay", "head_bob", &g.headBob, 0, 1},
        {"Gameplay", "explosive_size", &g.explosiveSize, 0, 3}, {"Gameplay", "time_of_day", &g.timeOfDay, 0, 3},
        {"Gameplay", "fire_spread", &g.fireSpread, 0, 1}, {"Gameplay", "day_cycle", &g.dayCycle, 0, 1},
        {"Gameplay", "weather", &g.weather, 0, 3}, {"Gameplay", "sand_erosion", &g.sandErosion, 0, 1},
        {"Gameplay", "flight_realism", &g.flightRealism, 0, 2}, {"Gameplay", "flight_control", &g.flightControl, 0, 1},
        {"Gameplay", "blackout", &g.blackout, 0, 1}, {"Gameplay", "invert_pitch", &g.invertPitch, 0, 1},
        {"Gameplay", "difficulty", &g.difficulty, 0, 2}, {"Gameplay", "auto_slowmo", &g.autoSlowMo, 0, 1},
        {"Gameplay", "aim_assist", &g.aimAssist, 0, 1}, {"Gameplay", "hide_hud", &g.hideHud, 0, 1},
        {"Gameplay", "structural_realism", &g.structuralRealism, 0, 3},
        {"Gameplay", "sim_timing", &g.simTiming, 0, 1},
        {"Gameplay", "interior_detail", &g.interiorDetail, 0, 3},
        {"Gameplay", "interior_walls", &g.interiorWalls, 0, 1},
        {"Gameplay", "dynamic_weather", &g.dynamicWeather, 0, 1},
        {"Gameplay", "objectives_collapsed", &g.objectivesCollapsed, 0, 1},
        {"Effects", "smoke", &e.smoke, 0, 3}, {"Effects", "dust", &e.dust, 0, 3},
        {"Effects", "fire", &e.fire, 0, 3}, {"Effects", "sparks", &e.sparks, 0, 3},
        {"Effects", "debris", &e.debris, 0, 3}, {"Effects", "lights", &e.lights, 0, 3},
        {"Effects", "screen", &e.screen, 0, 3}, {"Effects", "clean_view", &e.cleanView, 0, 1},
        {"Effects", "lens_drops", &e.lensDrops, 0, 1},
        {"Debug", "overlay", &d.overlay, 0, 1}, {"Debug", "wireframe", &d.wireframe, 0, 1},
        {"Debug", "show_colliders", &d.showColliders, 0, 1}, {"Debug", "god_mode", &d.godMode, 0, 1},
        {"Debug", "freeze_physics", &d.freezePhysics, 0, 1}, {"Debug", "show_chunk_bounds", &d.showChunkBounds, 0, 1},
        {"Debug", "structure_view", &d.structureView, 0, 1},
        {"SICD", "enabled", &scd.enabled, 0, 1},
        {"SICD", "preset", &scd.preset, 0, 3},
        {"SICD", "max_particles", &scd.maxParticles, 0, 100},
        {"SICD", "particle_multiplier", &scd.particleMultiplier, 1, 50},
        {"SICD", "process_distance", &scd.processDistance, 15, 300},
        {"SICD", "grounded_search_dist", &scd.groundedSearchDist, 1, 10},
        {"SICD", "grounded_weight_reduction", &scd.groundedWeightReduction, 10, 1000},
        {"SICD", "min_body_mass", &scd.minBodyMass, 25, 2000},
        {"SICD", "min_collapse_mass", &scd.minCollapseMass, 50, 5000},
        {"SICD", "update_time_ms", &scd.updateTimeMs, 0, 1000},
        {"SICD", "max_calculations", &scd.maxCalculations, 200, 25000},
        {"SICD", "seed", &scd.seed, 1, 999999},
        {"SICD", "sleep_control", &scd.sleepControl, 0, 1},
        {"SICD", "dust_unsettling", &scd.dustUnsettling, 0, 1},
        {"SICD", "collateral_damage", &scd.collateralDamage, 0, 1},
        {"SICD", "invincible_vehicles", &scd.invincibleVehicles, 0, 1},
        {"SICD", "player_impact_damage", &scd.playerImpactDamage, 0, 1},
        {"SICD", "mult_concrete", &scd.multConcrete, 10, 500},
        {"SICD", "mult_brick", &scd.multBrick, 10, 500},
        {"SICD", "mult_wood", &scd.multWood, 10, 500},
        {"SICD", "mult_metal", &scd.multMetal, 10, 500},
        {"SICD", "mult_glass", &scd.multGlass, 10, 500},
        {"SICD", "mult_plaster", &scd.multPlaster, 10, 500},
        {"SICD", "mult_stone", &scd.multStone, 10, 500},
        {"SICD", "mult_foliage", &scd.multFoliage, 10, 500},
    };
}

bool Settings::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) return false;
    std::map<std::string, std::string> kv;
    std::string line, section;
    while (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') { section = line.substr(1, line.find(']') - 1); continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        while (!k.empty() && k.back() == ' ') k.pop_back();
        while (!v.empty() && v.front() == ' ') v.erase(v.begin());
        kv[section + "." + k] = v;
    }
    for (auto& fd : fieldsOf(*this)) {
        auto it = kv.find(std::string(fd.section) + "." + fd.key);
        if (it == kv.end()) continue;
        int val = std::atoi(it->second.c_str());
        *fd.ptr = val < fd.lo ? fd.lo : (val > fd.hi ? fd.hi : val);
    }
    std::array<bool, ACT_COUNT> fromFile{};
    for (int a = 0; a < ACT_COUNT; ++a) {
        auto it = kv.find(std::string("Controls.bind_") + kActions[a].id);
        if (it != kv.end()) { controls.bind[a] = keyFromName(it->second); fromFile[a] = true; }
    }
    // F2 became the thunderstorm key: an older settings.ini that still has the screenshot on its
    // old default F2 (and no storm binding yet) moves the screenshot to F12.
    if (kv.find("Controls.bind_storm") == kv.end() && controls.bind[ACT_SCREENSHOT] == 113) controls.bind[ACT_SCREENSHOT] = 123;
    // layout migration: bindings still on an old default move to the new default
    int version = 1;
    if (auto it = kv.find("Controls.layout_version"); it != kv.end()) version = std::atoi(it->second.c_str());
    std::string note;
    if (version < 2) {
        for (const OldDefault& o : kLayout1)
            if (fromFile[o.action] && controls.bind[o.action] == o.key) controls.bind[o.action] = kActions[o.action].key;
        if (fromFile[ACT_THROTTLE_UP]) note = "Flight keys updated: W / S throttle, A / D bank, Q / E yaw, arrows pitch.";
    }
    if (version < 3) {
        // Default console key is now '/' (0xBF); swap old T / '/' defaults cleanly
        if (controls.bind[ACT_CONSOLE] == 0 || controls.bind[ACT_CONSOLE] == 'T') {
            if (controls.bind[ACT_CONSOLE_SLASH] == 0xBF) controls.bind[ACT_CONSOLE_SLASH] = 'T';
            controls.bind[ACT_CONSOLE] = 0xBF;
        }
    }
    // a newly added action whose default key the player already uses there stays unbound rather
    // than stealing it; any remaining clash leaves the player's own choice in place
    for (int a = 0; a < ACT_COUNT; ++a) {
        int o = bindingConflict(controls.bind, a);
        if (o < 0) continue;
        int loser = !fromFile[a] ? a : (!fromFile[o] ? o : (a > o ? a : o));
        if (!note.empty()) note += " ";
        note += std::string(kActions[loser].name) + " is unbound (" + keyName(controls.bind[loser]) + " is used by " +
                kActions[loser == a ? o : a].name + ").";
        controls.bind[loser] = 0;
    }
    // Guarantee primary command console is never left unbound if '/' is free
    if (controls.bind[ACT_CONSOLE] == 0) {
        controls.bind[ACT_CONSOLE] = 0xBF;
        if (bindingConflict(controls.bind, ACT_CONSOLE) >= 0) controls.bind[ACT_CONSOLE] = 0;
    }
    controls.migrationNote = note;
    if (video.preset != (int)Preset::Custom) applyPreset((Preset)video.preset);
    return true;
}

bool Settings::save(const std::string& path) const {
    std::ofstream f(path);
    if (!f) return false;
    f << "; ArchGame settings. Edit in game (Settings menu) or here.\n";
    std::string section;
    Settings& self = const_cast<Settings&>(*this);
    for (auto& fd : fieldsOf(self)) {
        if (section != fd.section) {
            if (fd.section != std::string("Video")) f << "\n";
            section = fd.section;
            f << "[" << section << "]\n";
        }
        f << fd.key << " = " << *fd.ptr << "\n";
        if (section == "Controls" && std::string(fd.key) == "toggle_crouch") {
            f << "layout_version = " << kBindingLayoutVersion << "\n";
            for (int a = 0; a < ACT_COUNT; ++a) f << "bind_" << kActions[a].id << " = " << keyName(controls.bind[a]) << "\n";
        }
    }
    return true;
}

}  // namespace ag
