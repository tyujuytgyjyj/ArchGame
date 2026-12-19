// Headless / Offscreen DirectX 11 Ultra Trailer Renderer for SINK (ArchGame).
// Runs inside Wine + DXVK + Xvfb on Kaggle (or native Windows) using the 100% real
// ArchGame DX11 Renderer, Simulation, Weather, Water/Tsunami, Aircraft, and Destruction.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "core/Log.h"
#include "core/Math.h"
#include "core/Settings.h"
#include "game/Game.h"
#include "ui/Input.h"
#include "render/Renderer.h"

namespace fs = std::filesystem;

namespace {

struct Keyframe {
    float t = 0.0f;
    ag::Vec3 pos{0, 20, 0};
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float fov = 60.0f;
};

struct TakeEvent {
    float t = 0.0f;
    std::string type;
    std::string detail;
    int buildingId = -1;
    ag::Vec3 pos{0, 0, 0};
    ag::Vec3 dir{0, 0, 1};
    float yaw = 0.0f;
    bool fired = false;
};

struct Take {
    int scene = 0;
    std::string mapId = "coastal_city";
    int todPreset = 0;
    bool storm = false;
    bool autoTrackTarget = false;
    float duration = 5.0f;
    std::vector<Keyframe> keyframes;
    std::vector<TakeEvent> events;
};

// Minimal, robust JSON reader tailored for director_takes/*.json
static void skipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}

static std::string parseString(const std::string& s, size_t& i) {
    skipWs(s, i);
    if (i >= s.size() || s[i] != '"') return "";
    ++i;
    std::string out;
    while (i < s.size() && s[i] != '"') {
        if (s[i] == '\\' && i + 1 < s.size()) {
            ++i;
            out.push_back(s[i++]);
        } else {
            out.push_back(s[i++]);
        }
    }
    if (i < s.size() && s[i] == '"') ++i;
    return out;
}

static double parseNumber(const std::string& s, size_t& i) {
    skipWs(s, i);
    size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    while (i < s.size() && (std::isdigit((unsigned char)s[i]) || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '-' || s[i] == '+')) {
        if ((s[i] == '-' || s[i] == '+') && i > start && s[i - 1] != 'e' && s[i - 1] != 'E') break;
        ++i;
    }
    return std::strtod(s.substr(start, i - start).c_str(), nullptr);
}

static bool parseBool(const std::string& s, size_t& i) {
    skipWs(s, i);
    if (s.compare(i, 4, "true") == 0) { i += 4; return true; }
    if (s.compare(i, 5, "false") == 0) { i += 5; return false; }
    return parseNumber(s, i) != 0.0;
}

static void skipValue(const std::string& s, size_t& i) {
    skipWs(s, i);
    if (i >= s.size()) return;
    if (s[i] == '"') { parseString(s, i); return; }
    if (s[i] == '{' || s[i] == '[') {
        char open = s[i], close = (open == '{') ? '}' : ']';
        int depth = 0;
        while (i < s.size()) {
            if (s[i] == '"') { parseString(s, i); continue; }
            if (s[i] == open) ++depth;
            else if (s[i] == close) { --depth; ++i; if (depth <= 0) break; continue; }
            ++i;
        }
        return;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
}

static ag::Vec3 parseVec3(const std::string& s, size_t& i) {
    ag::Vec3 v{0, 0, 0};
    skipWs(s, i);
    if (i < s.size() && s[i] == '[') {
        ++i;
        v.x = (float)parseNumber(s, i);
        skipWs(s, i); if (i < s.size() && s[i] == ',') ++i;
        v.y = (float)parseNumber(s, i);
        skipWs(s, i); if (i < s.size() && s[i] == ',') ++i;
        v.z = (float)parseNumber(s, i);
        skipWs(s, i);
        while (i < s.size() && s[i] != ']') ++i;
        if (i < s.size() && s[i] == ']') ++i;
    }
    return v;
}

static Keyframe parseKeyframe(const std::string& s, size_t& i) {
    Keyframe k;
    skipWs(s, i);
    if (i < s.size() && s[i] == '{') ++i;
    while (i < s.size()) {
        skipWs(s, i);
        if (i < s.size() && s[i] == '}') { ++i; break; }
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        std::string key = parseString(s, i);
        skipWs(s, i); if (i < s.size() && s[i] == ':') ++i;
        if (key == "t") k.t = (float)parseNumber(s, i);
        else if (key == "pos") k.pos = parseVec3(s, i);
        else if (key == "yaw") k.yaw = (float)parseNumber(s, i);
        else if (key == "pitch") k.pitch = (float)parseNumber(s, i);
        else if (key == "roll") k.roll = (float)parseNumber(s, i);
        else if (key == "fov") k.fov = (float)parseNumber(s, i);
        else skipValue(s, i);
    }
    return k;
}

static TakeEvent parseEvent(const std::string& s, size_t& i) {
    TakeEvent e;
    skipWs(s, i);
    if (i < s.size() && s[i] == '{') ++i;
    while (i < s.size()) {
        skipWs(s, i);
        if (i < s.size() && s[i] == '}') { ++i; break; }
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        std::string key = parseString(s, i);
        skipWs(s, i); if (i < s.size() && s[i] == ':') ++i;
        if (key == "t") e.t = (float)parseNumber(s, i);
        else if (key == "type") e.type = parseString(s, i);
        else if (key == "detail") e.detail = parseString(s, i);
        else if (key == "building_id") e.buildingId = (int)parseNumber(s, i);
        else if (key == "pos") e.pos = parseVec3(s, i);
        else if (key == "dir") e.dir = parseVec3(s, i);
        else if (key == "yaw") e.yaw = (float)parseNumber(s, i);
        else skipValue(s, i);
    }
    return e;
}

static bool loadTake(const std::string& path, Take& out) {
    std::ifstream f(path);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    std::string s = ss.str();
    size_t i = 0;
    skipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    ++i;
    while (i < s.size()) {
        skipWs(s, i);
        if (i < s.size() && s[i] == '}') break;
        if (i < s.size() && s[i] == ',') { ++i; continue; }
        std::string key = parseString(s, i);
        skipWs(s, i); if (i < s.size() && s[i] == ':') ++i;
        if (key == "scene") out.scene = (int)parseNumber(s, i);
        else if (key == "map_id") out.mapId = parseString(s, i);
        else if (key == "tod_preset") out.todPreset = (int)parseNumber(s, i);
        else if (key == "storm") out.storm = parseBool(s, i);
        else if (key == "auto_track_target") out.autoTrackTarget = parseBool(s, i);
        else if (key == "duration") out.duration = (float)parseNumber(s, i);
        else if (key == "keyframes") {
            skipWs(s, i);
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size()) {
                    skipWs(s, i);
                    if (i < s.size() && s[i] == ']') { ++i; break; }
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    out.keyframes.push_back(parseKeyframe(s, i));
                }
            }
        } else if (key == "events") {
            skipWs(s, i);
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size()) {
                    skipWs(s, i);
                    if (i < s.size() && s[i] == ']') { ++i; break; }
                    if (i < s.size() && s[i] == ',') { ++i; continue; }
                    out.events.push_back(parseEvent(s, i));
                }
            }
        } else {
            skipValue(s, i);
        }
    }
    return !out.keyframes.empty();
}

static float catmull(float p0, float p1, float p2, float p3, float u) {
    float u2 = u * u, u3 = u2 * u;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u3);
}

static float wrapAngleDiff(float from, float to) {
    float d = std::fmod(to - from, 6.2831853f);
    if (d > 3.14159265f) d -= 6.2831853f;
    if (d < -3.14159265f) d += 6.2831853f;
    return from + d;
}

static Keyframe evalSegment(const std::vector<Keyframe>& kfs, int segStart, int segEnd, float t) {
    if (segStart >= segEnd) return kfs[segStart];
    if (t <= kfs[segStart].t) return kfs[segStart];
    if (t >= kfs[segEnd].t) return kfs[segEnd];
    int i1 = segStart;
    while (i1 < segEnd - 1 && kfs[i1 + 1].t < t) ++i1;
    int i2 = i1 + 1;
    int i0 = std::max(segStart, i1 - 1);
    int i3 = std::min(segEnd, i2 + 1);
    float dt = std::max(1e-4f, kfs[i2].t - kfs[i1].t);
    float u = std::clamp((t - kfs[i1].t) / dt, 0.0f, 1.0f);

    // Unwrap yaw locally around kfs[i1].yaw so there is never an extra 360-deg spin.
    float y1 = kfs[i1].yaw;
    float y0 = wrapAngleDiff(y1, kfs[i0].yaw);
    float y2 = wrapAngleDiff(y1, kfs[i2].yaw);
    float y3 = wrapAngleDiff(y2, kfs[i3].yaw);

    Keyframe r;
    r.t = t;
    r.pos.x = catmull(kfs[i0].pos.x, kfs[i1].pos.x, kfs[i2].pos.x, kfs[i3].pos.x, u);
    r.pos.y = catmull(kfs[i0].pos.y, kfs[i1].pos.y, kfs[i2].pos.y, kfs[i3].pos.y, u);
    r.pos.z = catmull(kfs[i0].pos.z, kfs[i1].pos.z, kfs[i2].pos.z, kfs[i3].pos.z, u);
    r.yaw = catmull(y0, y1, y2, y3, u);
    r.pitch = catmull(kfs[i0].pitch, kfs[i1].pitch, kfs[i2].pitch, kfs[i3].pitch, u);
    r.roll = catmull(kfs[i0].roll, kfs[i1].roll, kfs[i2].roll, kfs[i3].roll, u);
    r.fov = catmull(kfs[i0].fov, kfs[i1].fov, kfs[i2].fov, kfs[i3].fov, u);
    return r;
}

static void yawPitchRollToBasis(float yaw, float pitch, float roll, ag::Vec3& fwd, ag::Vec3& up) {
    fwd = ag::normalize(ag::Vec3(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)));
    ag::Vec3 right = ag::normalize(ag::cross(fwd, ag::Vec3(0, 1, 0)));
    ag::Vec3 baseUp = ag::normalize(ag::cross(right, fwd));
    up = ag::normalize(baseUp * std::cos(roll) + right * std::sin(roll));
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLOSE || m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

}  // namespace

int main(int argc, char** argv) {
    std::string takePath;
    std::string outDir = "trailer_frames";
    std::string worldDir = ".";
    std::string presetStr = "ultra";
    int width = 1920, height = 1080, fps = 60;
    float stretchSec = -1.0f;
    int maxFrames = -1;
    int warmupFrames = 16;
    std::string diagSmokeDir;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--take" && i + 1 < argc) takePath = argv[++i];
        else if (a == "--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == "--world" && i + 1 < argc) worldDir = argv[++i];
        else if (a == "--preset" && i + 1 < argc) presetStr = argv[++i];
        else if (a == "--width" && i + 1 < argc) width = std::atoi(argv[++i]);
        else if (a == "--height" && i + 1 < argc) height = std::atoi(argv[++i]);
        else if (a == "--fps" && i + 1 < argc) fps = std::max(1, std::atoi(argv[++i]));
        else if (a == "--stretch" && i + 1 < argc) stretchSec = (float)std::atof(argv[++i]);
        else if ((a == "--max-frames" || a == "--frames") && i + 1 < argc) maxFrames = std::atoi(argv[++i]);
        else if (a == "--warmup" && i + 1 < argc) warmupFrames = std::max(0, std::atoi(argv[++i]));
        else if (a == "--diag-smoke" && i + 1 < argc) diagSmokeDir = argv[++i];
    }

    if (takePath.empty()) {
        std::fprintf(stderr, "Usage: SINK_TrailerRender.exe --take <take.json> --out <dir> [--fps 60] [--width 1920] [--height 1080] [--preset ultra|high|medium] [--stretch sec] [--max-frames n]\n");
        return 2;
    }

    Take take;
    if (!loadTake(takePath, take)) {
        std::fprintf(stderr, "Failed to parse take JSON: %s\n", takePath.c_str());
        return 3;
    }

    std::error_code ec;
    fs::create_directories(outDir, ec);
    ag::logInit("trailer_render.log");

    WNDCLASSA wc{};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "SINKTrailerRenderWin";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("SINKTrailerRenderWin", "SINK Trailer Render", WS_POPUP,
                              0, 0, width, height, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        std::fprintf(stderr, "CreateWindowA failed\n");
        return 4;
    }
    ShowWindow(hwnd, SW_SHOW);

    ag::Game game;
    game.setAutoOobe(false);
    game.setAutoTutorial(false);
    game.start(worldDir, "trailer_settings.ini");

    ag::Preset preset = ag::Preset::Ultra;
    if (presetStr == "high") preset = ag::Preset::High;
    else if (presetStr == "medium") preset = ag::Preset::Medium;
    else if (presetStr == "low") preset = ag::Preset::Low;
    game.settings().applyPreset(preset);
    game.settings().video.fpsLimit = 0;
    game.settings().video.vsync = 0;
    game.settings().video.showFps = 0;
    game.settings().video.resolutionScale = 100;
    game.settings().gameplay.hideHud = 1;
    game.settings().gameplay.crosshair = 0;
    game.settings().gameplay.hints = 0;
    game.settings().gameplay.dayCycle = 0;
    game.settings().gameplay.dynamicWeather = 0;
    game.settings().gameplay.simTiming = 1;

    auto applyTod = [&](int tod) {
        if (tod == 1) {
            game.settings().gameplay.timeOfDay = 1; // Golden Sunset
            game.setHours(17.4f);
        } else if (tod == 2) {
            game.settings().gameplay.timeOfDay = 3; // Night
            game.setHours(23.5f);
        } else {
            game.settings().gameplay.timeOfDay = 0; // Noon Daytime
            game.setHours(12.5f);
        }
    };
    applyTod(take.todPreset);

    ag::Renderer renderer;
    std::string err;
    if (!renderer.init(hwnd, width, height, game.settings(), err, false)) {
        std::fprintf(stderr, "Renderer::init failed: %s\n", err.c_str());
        return 5;
    }

    {
        ag::Vec3 f0, u0;
        yawPitchRollToBasis(take.keyframes[0].yaw, take.keyframes[0].pitch, take.keyframes[0].roll, f0, u0);
        game.setTrailerCamera(true, take.keyframes[0].pos, f0, u0, take.keyframes[0].fov);
    }
    ag::Input initIn;
    for (int i = 0; i < 1200 && game.state() == ag::GameState::Loading; ++i) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        game.update(1.0f / 60.0f, initIn, width, height);
        Sleep(5);
    }
    if (!game.selectMap(take.mapId, true)) {
        std::fprintf(stderr, "selectMap(%s) failed\n", take.mapId.c_str());
        return 6;
    }

    ag::Input input;
    ag::Simulation* boundSim = nullptr;
    const float dt = 1.0f / (float)fps;

    // Split keyframes into segments on [K] Cut (dt <= 0.05s)
    std::vector<std::pair<int, int>> segs;
    int sStart = 0;
    for (int i = 1; i < (int)take.keyframes.size(); ++i) {
        if (take.keyframes[i].t - take.keyframes[i - 1].t <= 0.05f) {
            segs.push_back({sStart, i - 1});
            sStart = i;
        }
    }
    segs.push_back({sStart, (int)take.keyframes.size() - 1});

    // Place camera at start immediately so chunk streaming centers on the shot
    {
        ag::Vec3 f0, u0;
        const auto& k0 = take.keyframes[0];
        yawPitchRollToBasis(k0.yaw, k0.pitch, k0.roll, f0, u0);
        game.setTrailerCamera(true, k0.pos, f0, u0, k0.fov);
    }

    // Pump loading until spawnReady (background thread loads world/assets)
    for (int i = 0; i < 15000 && (!game.spawnReady() || !game.sim()); ++i) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        game.update(dt, input, width, height);
        if (game.sim() != boundSim) {
            boundSim = game.sim();
            renderer.setWorld(boundSim, boundSim ? &game.props() : nullptr, boundSim ? &game.interiors() : nullptr);
        }
        if (!game.spawnReady() || !game.sim()) Sleep(20);
    }

    if (game.state() == ag::GameState::LoadFailed) {
        std::fprintf(stderr, "ERROR: Map load failed! Aborting render.\n");
        renderer.shutdown();
        ag::logShutdown();
        return 6;
    }

    // Re-apply take TOD after world load so map default activeMap_.timeOfDay does not override daytime takes
    applyTod(take.todPreset);

    if (take.storm && game.sim()) {
        game.weather().toggleStorm();
    }

    // Pre-stream voxels around initial camera pose and lock trailer camera before warmup
    if (game.sim() && !take.keyframes.empty()) {
        game.sim()->preload(take.keyframes[0].pos, (float)game.settings().video.renderDistance);
        ag::Vec3 f0, u0;
        yawPitchRollToBasis(take.keyframes[0].yaw, take.keyframes[0].pitch, take.keyframes[0].roll, f0, u0);
        game.setTrailerCamera(true, take.keyframes[0].pos, f0, u0, take.keyframes[0].fov);
    }

    // Warm up streaming + TAA + exposure at initial camera pose
    for (int w = 0; w < warmupFrames; ++w) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }
        game.update(dt, input, width, height);
        if (game.sim() != boundSim) {
            boundSim = game.sim();
            renderer.setWorld(boundSim, boundSim ? &game.props() : nullptr, boundSim ? &game.interiors() : nullptr);
        }
        renderer.render(game.frame(), game.ui(), game.sim());
        renderer.present();
    }

    float rawDur = std::max(0.1f, take.duration);
    float outDur = (stretchSec > 0.0f) ? stretchSec : rawDur;
    int totalFrames = std::max(1, (int)std::lround(outDur * (float)fps));
    if (maxFrames > 0) totalFrames = std::min(totalFrames, maxFrames);

    // If dual-path auto_track_target (e.g., take_12 dogfight):
    // Segment 0 = Lead F-16C flight path, Segment 1 = Camera 3D position + lookAt(Lead F-16C).
    bool dualTrack = take.autoTrackTarget && segs.size() >= 2;
    int leadPlaneIdx = -1;
    int wingPlaneIdx = -1;
    if (dualTrack && !game.planes().empty()) {
        // Pick an F-16C if available, else plane 0
        for (int i = 0; i < (int)game.planes().size(); ++i) {
            if (game.planes()[i].type == 1 || game.planes()[i].type == 2) { leadPlaneIdx = i; break; }
        }
        if (leadPlaneIdx < 0) leadPlaneIdx = 0;
        if (game.planes().size() > 1) wingPlaneIdx = (leadPlaneIdx == 0) ? 1 : 0;
    }

    std::printf("SINK_TrailerRender: map=%s preset=%s res=%dx%d fps=%d frames=%d dualTrack=%d adapter=%s\n",
                take.mapId.c_str(), presetStr.c_str(), width, height, fps, totalFrames,
                dualTrack ? 1 : 0, renderer.adapterName().c_str());
    std::fflush(stdout);

    struct PinnedPlane { size_t idx; ag::Vec3 pos; ag::Quat rot; };
    std::vector<PinnedPlane> pinnedPlanes;
    auto tBench0 = std::chrono::steady_clock::now();
    for (int f = 0; f < totalFrames; ++f) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageA(&msg); }

        float normU = (totalFrames > 1) ? ((float)f / (float)(totalFrames - 1)) : 0.0f;
        float rawT = normU * rawDur;

        // Fire timed events
        for (auto& ev : take.events) {
            if (ev.fired || ev.t > rawT + 0.001f) continue;
            ev.fired = true;
            if (ev.type == "tsunami" && game.sim()) {
                ag::Vec2 d{ev.dir.x, ev.dir.z};
                if (std::hypot(d.x, d.y) < 0.01f) d = ag::Vec2(1.0f, 0.0f);
                game.sim()->waterSim().triggerWave(12.0f, 24.0f, d);
            } else if (ev.type == "weather" && ev.detail == "storm" && game.sim()) {
                if (!game.weather().out().manualStorm) game.weather().toggleStorm();
            } else if (ev.type == "tod" || ev.type == "time_of_day") {
                if (ev.detail == "Golden Sunset") applyTod(1);
                else if (ev.detail == "Night") applyTod(2);
                else applyTod(0);
            } else if (ev.type == "spawn_aircraft" && game.sim()) {
                std::string needle = ev.detail;
                for (char& c : needle) c = (char)std::tolower((unsigned char)c);
                if (needle.find("f-16") != std::string::npos || needle.find("f16") != std::string::npos) needle = "f16";
                else if (needle.find("b-52") != std::string::npos || needle.find("b52") != std::string::npos) needle = "b52";
                else if (needle.find("p-51") != std::string::npos || needle.find("p51") != std::string::npos) needle = "p51";
                const auto& defs = game.aircraftTypes();
                int acIdx = -1;
                for (int ai = 0; ai < (int)defs.size(); ++ai) {
                    std::string s = defs[ai].name + " " + defs[ai].file;
                    for (char& c : s) c = (char)std::tolower((unsigned char)c);
                    if (s.find(needle) != std::string::npos) { acIdx = ai; break; }
                }
                if (acIdx >= 0) {
                    const auto& d = defs[acIdx];
                    float gy = game.sim()->terrain().height(ev.pos.x, ev.pos.z);
                    bool onGround = (ev.pos.y <= gy + 8.0f);
                    ag::Vec3 spPos = onGround ? ag::Vec3(ev.pos.x, gy, ev.pos.z) : ev.pos;
                    float spd = onGround ? 0.0f : ag::length(ev.dir);
                    ag::Plane pl;
                    pl.type = acIdx;
                    pl.parkPos = spPos;
                    pl.parkYaw = ev.yaw;
                    pl.fm.init(&d, spPos, ev.yaw, onGround, spd);
                    pl.fm.engineRunning = !onGround;
                    pl.gearDown = onGround;
                    pl.throttle = onGround ? 0.0f : 1.0f;
                    pl.engineOn = !onGround;
                    for (const auto& g : d.guns) pl.ammo.push_back(g.ammo);
                    pl.gunPhase.assign(d.guns.size(), 0.0f);
                    for (const auto& b : d.bombs) pl.bombsLeft += b.count;
                    pl.trackLast.assign(d.gear.size(), ag::Vec3());
                    pl.trackValid.assign(d.gear.size(), false);
                    size_t pidx = game.planes().size();
                    ag::Quat prot = pl.fm.rot;
                    game.planes().push_back(std::move(pl));
                    if (ag::length(ev.dir) < 0.01f) {
                        pinnedPlanes.push_back({pidx, pl.fm.pos, prot});
                    }
                }
            } else if (ev.type == "smoke_room" && game.sim()) {
                float gy = game.sim()->terrain().height(ev.pos.x, ev.pos.z) + 0.25f;
                ag::Vec3 org(ev.pos.x, (ev.pos.y > 0.1f) ? ev.pos.y : gy, ev.pos.z);
                int vx0 = (int)std::floor(org.x / ag::VS);
                int vy0 = (int)std::floor(org.y / ag::VS);
                int vz0 = (int)std::floor(org.z / ag::VS);
                int sx = (int)std::lround(6.0f / ag::VS);
                int sy = (int)std::lround(4.0f / ag::VS);
                int sz = (int)std::lround(6.0f / ag::VS);
                for (int y = vy0; y < vy0 + sy; ++y) {
                    for (int z = vz0; z < vz0 + sz; ++z) {
                        for (int x = vx0; x < vx0 + sx; ++x) {
                            bool wall = (x <= vx0 + 1 || x >= vx0 + sx - 2 ||
                                         y <= vy0 + 1 || y >= vy0 + sy - 2 ||
                                         z <= vz0 + 1 || z >= vz0 + sz - 2);
                            bool frontWin = (z <= vz0 + 1 || z >= vz0 + sz - 2) && (x >= vx0 + 3 && x < vx0 + sx - 3) && (y >= vy0 + 3 && y < vy0 + sy - 3);
                            if (frontWin) game.sim()->voxels().set(x, y, z, 85); // clear sealed observation glass
                            else if (wall) game.sim()->voxels().set(x, y, z, 5); // light concrete walls
                            else game.sim()->voxels().set(x, y, z, 0);
                        }
                    }
                }
                game.particles().light(org + ag::Vec3(3.0f, 2.4f, 3.0f), ag::Vec3(2.2f, 2.1f, 2.0f), 9.0f, 15.0f);
            } else if (ev.type == "inject_smoke" && game.sim()) {
                game.sim()->smoke().inject(ev.pos, 2.8f, 0.85f, 0.80f, ev.dir, 1.15f, game.sim()->voxels(), game.sim()->terrain());
                game.particles().smokeRoomPuff(ev.pos, 1.15f, 0.35f);
            } else if (ev.type == "carve_hole" && game.sim()) {
                float r = (ev.yaw > 0.1f) ? ev.yaw : 1.25f;
                game.sim()->destruction().carve(ev.pos, r, 2.2f, true);
                game.sim()->smoke().notifyWorldCarved(ev.pos - ag::Vec3(r), ev.pos + ag::Vec3(r), game.sim()->voxels(), game.sim()->terrain());
                game.particles().dust(ev.pos, 0.8f, 0xFF888888, 12);
            } else if (ev.type == "structure_view") {
                bool on = (ev.yaw > 0.5f || ev.detail == "on");
                const_cast<ag::Settings&>(game.settings()).debug.structureView = on ? 1 : 0;
                const_cast<ag::Settings&>(game.settings()).gameplay.hideHud = on ? 0 : 1;
            } else if (ev.type == "launch_body" && game.sim()) {
                ag::VoxelGrid vg;
                vg.resize(10, 6, 12); vg.vs = ag::VS;
                std::fill(vg.v.begin(), vg.v.end(), (uint8_t)120);
                game.sim()->destruction().spawnBody(vg, ev.pos, ag::Quat(), ev.dir, ag::Vec3(0.15f, 0.35f, 0.1f), 1);
            } else if (ev.type == "build_wood_stack" && game.sim()) {
                float gy = game.sim()->terrain().height(ev.pos.x, ev.pos.z) + 0.15f;
                ag::Vec3 org(ev.pos.x, (ev.pos.y > 0.1f) ? ev.pos.y : gy, ev.pos.z);
                int vx0 = (int)std::floor(org.x / ag::VS);
                int vy0 = (int)std::floor(org.y / ag::VS);
                int vz0 = (int)std::floor(org.z / ag::VS);
                int sx = (int)std::lround(2.5f / ag::VS);
                int sy = (int)std::lround(2.0f / ag::VS);
                int sz = (int)std::lround(2.5f / ag::VS);
                for (int y = vy0; y < vy0 + sy; ++y)
                    for (int z = vz0; z < vz0 + sz; ++z)
                        for (int x = vx0; x < vx0 + sx; ++x)
                            game.sim()->voxels().set(x, y, z, 122);
                game.sim()->destruction().ignite(org + ag::Vec3(1.25f, 0.5f, 1.25f), 1.4f);
            } else if (ev.type == "build_brick_building" && game.sim()) {
                float gy = game.sim()->terrain().height(ev.pos.x, ev.pos.z);
                ag::Vec3 org(ev.pos.x, (ev.pos.y > 0.1f) ? ev.pos.y : gy, ev.pos.z);
                int ox = (int)std::floor(org.x / ag::VS);
                int oy = (int)std::floor(org.y / ag::VS);
                int oz = (int)std::floor(org.z / ag::VS);
                auto& vox = game.sim()->voxels();
                auto brickAt = [&](int x, int y, int z) -> uint8_t {
                    uint32_t h = (uint32_t)(x * 73856093 ^ y * 19349663 ^ z * 83492791);
                    // Horizontal mortar/course variation + brick_red_0..3 (17..20) & brick_brown_0 (21)
                    if ((y & 1) == 0 && (h & 7u) == 0u) return 21;
                    return (uint8_t)(17u + ((h >> 3) & 3u));
                };
                auto setBox = [&](int x0, int y0, int z0, int x1, int y1, int z1, uint8_t mat) {
                    for (int y = oy + y0; y < oy + y1; ++y)
                        for (int z = oz + z0; z < oz + z1; ++z)
                            for (int x = ox + x0; x < ox + x1; ++x)
                                vox.set(x, y, z, mat);
                };
                auto setBrickWall = [&](int x0, int y0, int z0, int x1, int y1, int z1) {
                    for (int y = oy + y0; y < oy + y1; ++y)
                        for (int z = oz + z0; z < oz + z1; ++z)
                            for (int x = ox + x0; x < ox + x1; ++x)
                                vox.set(x, y, z, brickAt(x, y, z));
                };
                auto setWindow = [&](int x0, int y0, int z0, int x1, int y1, int z1, int axis) {
                    // axis: 0 = facing Z, 1 = facing X
                    for (int y = oy + y0; y < oy + y1; ++y) {
                        for (int z = oz + z0; z < oz + z1; ++z) {
                            for (int x = ox + x0; x < ox + x1; ++x) {
                                int lx = x - ox - x0, ly = y - oy - y0, lz = z - oz - z0;
                                int w = (axis == 0) ? (x1 - x0) : (z1 - z0);
                                int u = (axis == 0) ? lx : lz;
                                int h = y1 - y0;
                                bool frame = (u == 0 || u == w - 1 || ly == 0 || ly == h - 1 || u == w / 3 || u == (2 * w) / 3 || ly == h / 2);
                                vox.set(x, y, z, frame ? 120 : 88); // container_green frame + glass_dark panes
                            }
                        }
                    }
                };
                // 1. Main 2-story brick hall (32x28x24 voxels = 8m x 7m x 6m)
                setBox(0, 0, 0, 32, 2, 24, 9); // concrete_dark_0 plinth
                setBrickWall(0, 2, 0, 32, 28, 2);
                setBrickWall(0, 2, 22, 32, 28, 24);
                setBrickWall(0, 2, 2, 2, 28, 22);
                setBrickWall(30, 2, 2, 32, 28, 22);
                // Concrete belt course & stone sills
                setBox(-1, 14, -1, 33, 15, 25, 6);
                // Interior wood floor
                setBox(2, 14, 2, 30, 15, 22, 125);
                // Sloped pitched slate roof (roof_slate_0..2 = 136..138)
                for (int step = 0; step < 8; ++step) {
                    int zA = -1 + step, zB = 25 - step;
                    setBrickWall(0, 28 + step, zA + 1, 2, 29 + step, zB - 1);
                    setBrickWall(30, 28 + step, zA + 1, 32, 29 + step, zB - 1);
                    setBox(-1, 28 + step, zA, 33, 29 + step, zA + 2, (uint8_t)(136 + (step % 3)));
                    setBox(-1, 28 + step, zB - 2, 33, 29 + step, zB, (uint8_t)(136 + (step % 3)));
                }
                setBox(-1, 36, 7, 33, 37, 17, 137);
                // Tall brick chimney on front-left corner rising to y=46 (11.5m)
                setBrickWall(2, 2, -2, 8, 46, 4);
                setBox(1, 46, -3, 9, 47, 5, 5); // concrete cap
                setBox(4, 42, 0, 6, 47, 2, 0); // flue opening
                // Upper-story green-framed multi-pane windows
                setWindow(12, 18, 0, 21, 25, 2, 0);
                setWindow(23, 18, 0, 29, 25, 2, 0);
                setWindow(30, 18, 7, 32, 25, 17, 1);

                // 2. Projecting 1-story brick annex (-z/+x front corner, 16x14x14 voxels)
                setBox(18, 0, -10, 34, 2, 2, 9);
                setBrickWall(18, 2, -10, 34, 14, -8);
                setBrickWall(18, 2, -8, 20, 14, 2);
                setBrickWall(32, 2, -8, 34, 14, 2);
                setBox(17, 1, -11, 35, 2, -8, 6); // stone trim
                // Prominent 3x2 green-framed window on annex front
                setWindow(21, 4, -10, 30, 11, -8, 0);
                setBox(20, 3, -11, 31, 4, -9, 5); // window sill
                // Sloped slate lean-to roof over annex
                for (int s2 = 0; s2 < 5; ++s2) {
                    int zTop = -11 + s2 * 2;
                    setBox(17, 14 + s2, zTop, 35, 15 + s2, zTop + 3, (uint8_t)(136 + (s2 % 2)));
                }

                // 3. Stacked wooden crates right beside the annex (+x/-z sunlit corner)
                auto addCrate = [&](int cx, int cy, int cz, int cw, int ch, int cd) {
                    for (int y = oy + cy; y < oy + cy + ch; ++y)
                        for (int z = oz + cz; z < oz + cz + cd; ++z)
                            for (int x = ox + cx; x < ox + cx + cw; ++x) {
                                bool edge = (x == ox + cx || x == ox + cx + cw - 1 || y == oy + cy || y == oy + cy + ch - 1 || z == oz + cz || z == oz + cz + cd - 1);
                                vox.set(x, y, z, edge ? 125 : (uint8_t)(122 + ((x + y + z) % 3)));
                            }
                };
                addCrate(34, 0, -9, 7, 6, 7);   // large lower crate
                addCrate(35, 6, -8, 5, 5, 5);   // upper crate
                addCrate(36, 0, -2, 6, 5, 6);   // adjacent crate
                addCrate(27, 0, -15, 5, 4, 5);  // foreground crate
                game.sim()->destruction().ignite(org + ag::Vec3(36 * ag::VS, 4 * ag::VS, -6 * ag::VS), 1.6f);
                game.sim()->destruction().ignite(org + ag::Vec3(37 * ag::VS, 8 * ag::VS, -5 * ag::VS), 1.4f);
                uint32_t bid = game.sim()->destruction().structural().registerRuntimeBuilding(ox - 1, oy, oz - 12, ox + 35, oy + 47, oz + 25, 3, 2);
                game.sim()->destruction().structural().buildAndSolveSync(bid, 2);
            } else if (ev.type == "ignite" && game.sim()) {
                game.sim()->destruction().ignite(ev.pos, 1.6f);
            } else if (ev.type == "extinguish" && game.sim()) {
                ag::Vec3 d = ag::normalize(ev.dir);
                game.sim()->smoke().applyExtinguisher(ev.pos, d, 10.5f, dt * 3.0f, game.sim()->voxels(), game.sim()->terrain());
                game.particles().applyExtinguisherToParticles(ev.pos, d, 10.5f, dt * 3.0f);
                game.particles().extinguisherSpray(ev.pos, d, 10.5f, dt * 3.0f);
                for (float t = 1.0f; t <= 11.0f; t += 1.25f) {
                    game.sim()->destruction().extinguish(ev.pos + d * t, 3.2f);
                }
            } else if (ev.type == "spawn_vehicle" && game.sim()) {
                if (!game.vehicles().vehicles().empty()) {
                    ag::Vehicle& v = game.vehicles().vehicles()[0];
                    ag::Vec3 vp = ev.pos;
                    vp.y = game.sim()->terrain().height(vp.x, vp.z);
                    v.pos = vp;
                    v.homePos = vp;
                    v.yaw = ev.yaw;
                    v.vel = ag::Vec3(0, 0, 0);
                    v.speed = 0.0f;
                    v.wreck = false;
                    v.hp = v.maxHp;
                }
            } else if (ev.type == "explode" && game.sim()) {
                float r = (ev.yaw > 0.1f) ? ev.yaw : 2.5f;
                game.sim()->destruction().explode(ev.pos, r, 2.0f);
                if (!(game.settings().sicd.enabled && game.settings().sicd.invincibleVehicles)) {
                    game.vehicles().damageNear(ev.pos, r, 2.0f, nullptr, game.sim(), nullptr, &game.particles());
                }
            } else if (ev.type == "demolish_foundation" && game.sim()) {
                const auto& B = game.sim()->data().buildings;
                if (ev.buildingId >= 0 && ev.buildingId < (int)B.size()) {
                    const auto& b = B[ev.buildingId];
                    float fy = b.baseY + 1.5f;
                    for (int ix = 0; ix < 3; ++ix) {
                        for (int iz = 0; iz < 3; ++iz) {
                            float px = b.x0 + (b.x1 - b.x0) * (0.15f + 0.35f * ix);
                            float pz = b.z0 + (b.z1 - b.z0) * (0.15f + 0.35f * iz);
                            game.sim()->destruction().explode(ag::Vec3(px, fy, pz), 9.0f, 5.0f);
                        }
                    }
                } else {
                    game.sim()->destruction().explode(ev.pos, 12.0f, 5.0f);
                }
            }
        }

        ag::Vec3 camPos, camFwd, camUp;
        float camFov = 60.0f;

        if (dualTrack) {
            float t0 = take.keyframes[segs[0].first].t;
            float t1 = take.keyframes[segs[0].second].t;
            Keyframe pk = evalSegment(take.keyframes, segs[0].first, segs[0].second, t0 + normU * (t1 - t0));
            Keyframe pkNext = evalSegment(take.keyframes, segs[0].first, segs[0].second, std::min(t1, t0 + normU * (t1 - t0) + 0.1f));
            ag::Vec3 pFwd = ag::normalize(pkNext.pos - pk.pos);
            if (ag::length(pFwd) < 0.01f) yawPitchRollToBasis(pk.yaw, pk.pitch, 0.0f, pFwd, camUp);

            float pyaw = std::atan2(-pFwd.x, -pFwd.z);
            float ppitch = std::asin(std::clamp(pFwd.y, -0.99f, 0.99f));
            ag::Quat pRot = ag::Quat::axisAngle(ag::Vec3(0, 1, 0), pyaw) * ag::Quat::axisAngle(ag::Vec3(1, 0, 0), ppitch);
            if (leadPlaneIdx >= 0 && leadPlaneIdx < (int)game.planes().size()) {
                auto& pl = game.planes()[leadPlaneIdx];
                pl.fm.pos = pk.pos;
                pl.fm.vel = pFwd * 165.0f;
                pl.fm.rot = pRot;
                pl.throttle = 1.0f;
                pl.gearDown = false;
            }
            if (wingPlaneIdx >= 0 && wingPlaneIdx < (int)game.planes().size()) {
                auto& wl = game.planes()[wingPlaneIdx];
                wl.fm.pos = pk.pos - pFwd * 38.0f + ag::Vec3(6.0f, 3.5f, 0.0f);
                wl.fm.vel = pFwd * 165.0f;
                wl.fm.rot = pRot;
                wl.throttle = 1.0f;
                wl.gearDown = false;
            }

            float c0 = take.keyframes[segs[1].first].t;
            float c1 = take.keyframes[segs[1].second].t;
            Keyframe ck = evalSegment(take.keyframes, segs[1].first, segs[1].second, c0 + normU * (c1 - c0));
            camPos = ck.pos;
            camFwd = ag::normalize(pk.pos - camPos);
            camUp = ag::Vec3(0, 1, 0);
            camFov = ck.fov;
        } else {
            // Find active segment containing rawT
            int activeSeg = (int)segs.size() - 1;
            for (int si = 0; si < (int)segs.size(); ++si) {
                if (rawT <= take.keyframes[segs[si].second].t + 1e-3f) { activeSeg = si; break; }
            }
            Keyframe k = evalSegment(take.keyframes, segs[activeSeg].first, segs[activeSeg].second, rawT);
            camPos = k.pos;
            yawPitchRollToBasis(k.yaw, k.pitch, k.roll, camFwd, camUp);
            camFov = k.fov;
        }

        game.setTrailerCamera(true, camPos, camFwd, camUp, camFov);
        game.update(dt, input, width, height);
        for (const auto& pp : pinnedPlanes) {
            if (pp.idx < game.planes().size()) {
                auto& pl = game.planes()[pp.idx];
                pl.fm.pos = pp.pos;
                pl.fm.vel = ag::Vec3(0, 0, 0);
                pl.fm.rot = pp.rot;
            }
        }
        if (game.sim() != boundSim) {
            boundSim = game.sim();
            renderer.setWorld(boundSim, boundSim ? &game.props() : nullptr, boundSim ? &game.interiors() : nullptr);
        }

        if (!diagSmokeDir.empty() && game.sim() && (f == 16 || f == 32 || f == 52 || f == 78)) {
            fs::create_directories(diagSmokeDir, ec);
            const auto& sm = game.sim()->smoke();
            ag::Vec3 org = sm.origin();
            // Dump XZ slice at y=8.0m and XY slice at z=-192.0m (covering x:[-49..-35], y:[5..13], z:[-199..-185])
            auto dumpSlice = [&](const std::string& fname, bool xyMode) {
                const int W = 140, H = 140;
                std::vector<uint8_t> rgb(W * H * 3, 0);
                for (int py = 0; py < H; ++py) {
                    for (int px = 0; px < W; ++px) {
                        float u = (px + 0.5f) / (float)W;
                        float v = 1.0f - (py + 0.5f) / (float)H;
                        ag::Vec3 wp = xyMode
                            ? ag::Vec3(-49.0f + u * 14.0f, 4.5f + v * 11.0f, -192.0f)
                            : ag::Vec3(-49.0f + u * 14.0f, 8.0f, -199.0f + v * 14.0f);
                        bool sol = sm.isSolidAt(wp);
                        float d = sm.densityAt(wp);
                        uint8_t r = 24, g = 26, b = 30;
                        if (sol) { r = 220; g = 70; b = 60; } // red = solid wall
                        else if (d > 0.002f) {
                            float k = std::clamp(d * 0.85f, 0.0f, 1.0f);
                            r = (uint8_t)(24 + 40 * k);
                            g = (uint8_t)(26 + 215 * k);
                            b = (uint8_t)(30 + 225 * k); // cyan = SmokeField density
                        }
                        size_t o = ((size_t)py * W + px) * 3;
                        rgb[o] = r; rgb[o + 1] = g; rgb[o + 2] = b;
                    }
                }
                // Overlay smoke particle centers & radii as yellow dots/rings
                for (const auto& pt : game.particles().items()) {
                    if (pt.type != ag::PType::Smoke) continue;
                    float u = (pt.p.x - (-49.0f)) / 14.0f;
                    float v = xyMode ? (pt.p.y - 4.5f) / 11.0f : (pt.p.z - (-199.0f)) / 14.0f;
                    float sliceDist = xyMode ? std::fabs(pt.p.z - (-192.0f)) : std::fabs(pt.p.y - 8.0f);
                    if (sliceDist > 2.0f) continue;
                    int cx = (int)(u * W), cy = (int)((1.0f - v) * H);
                    int radPx = std::max(1, (int)(pt.size * (W / 14.0f)));
                    for (int dy = -radPx; dy <= radPx; ++dy) {
                        for (int dx = -radPx; dx <= radPx; ++dx) {
                            int dist2 = dx * dx + dy * dy;
                            if (dist2 > radPx * radPx) continue;
                            bool edge = (dist2 >= (radPx - 1) * (radPx - 1));
                            bool center = (dist2 <= 2);
                            if (!edge && !center) continue;
                            int x = cx + dx, y = cy + dy;
                            if (x < 0 || x >= W || y < 0 || y >= H) continue;
                            size_t o = ((size_t)y * W + x) * 3;
                            if (center) { rgb[o] = 255; rgb[o+1] = 240; rgb[o+2] = 40; }
                            else { rgb[o] = 200; rgb[o+1] = 170; rgb[o+2] = 30; }
                        }
                    }
                }
                std::FILE* fp = std::fopen((fs::path(diagSmokeDir) / fname).string().c_str(), "wb");
                if (fp) {
                    std::fprintf(fp, "P6\n%d %d\n255\n", W, H);
                    std::fwrite(rgb.data(), 1, rgb.size(), fp);
                    std::fclose(fp);
                }
            };
            char fn1[64], fn2[64];
            std::snprintf(fn1, sizeof(fn1), "slice_xz_%06d.ppm", f);
            std::snprintf(fn2, sizeof(fn2), "slice_xy_%06d.ppm", f);
            dumpSlice(fn1, false);
            dumpSlice(fn2, true);
        }
        if (diagSmokeDir.empty()) {
            char frameName[64];
            std::snprintf(frameName, sizeof(frameName), "frame_%06d.bmp", f);
            renderer.requestScreenshot((fs::path(outDir) / frameName).string());
            renderer.render(game.frame(), game.ui(), game.sim());
            renderer.present();
        }

        if ((f + 1) % 30 == 0 || f == 0 || f == totalFrames - 1) {
            double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - tBench0).count();
            std::printf("  frame %d/%d (%.2fs elapsed, %.2fs/frame)\n", f + 1, totalFrames, el, el / (f + 1));
            std::fflush(stdout);
        }
    }

    renderer.shutdown();
    ag::logShutdown();
    return 0;
}
