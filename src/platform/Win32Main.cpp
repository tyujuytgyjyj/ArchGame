// Windows entry point: window, raw mouse input, frame loop, FPS limiter,
// borderless fullscreen, error reporting.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

extern "C" {
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}
#include <mmsystem.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

#include "core/Log.h"
#include "game/Game.h"
#include "platform/Launcher.h"
#include "render/Renderer.h"

using namespace ag;

namespace {
// ---- game controllers: XInput is loaded at runtime (no hard dependency); joysticks via winmm
struct XPadState { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
typedef DWORD(WINAPI* XInputGetStateFn)(DWORD, XPadState*);
XInputGetStateFn gXInputGetState = nullptr;
double gPadRetry = 0, gJoyRetry = 0;
bool gJoyOk = false;
JOYCAPSA gJoyCaps{};

float stickAxis(SHORT v, float dead) {
    float f = v / 32767.0f;
    f = std::max(-1.0f, std::min(1.0f, f));
    float a = std::fabs(f);
    if (a < dead) return 0.0f;
    return (f < 0 ? -1.0f : 1.0f) * (a - dead) / (1.0f - dead);
}
float joyAxis(DWORD v, UINT lo, UINT hi) {
    if (hi <= lo) return 0;
    float f = ((float)v - (float)lo) / (float)(hi - lo) * 2.0f - 1.0f;
    float a = std::fabs(f);
    if (a < 0.04f) return 0.0f;
    return (f < 0 ? -1.0f : 1.0f) * (a - 0.04f) / 0.96f;
}

void pollControllers(Input& in, double now) {
    // gamepad (first connected XInput pad)
    if (!gXInputGetState) {
        static bool tried = false;
        if (!tried) {
            tried = true;
            const char* dlls[] = {"xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"};
            for (const char* d : dlls)
                if (HMODULE m = LoadLibraryA(d)) {
                    gXInputGetState = (XInputGetStateFn)(void*)GetProcAddress(m, "XInputGetState");
                    if (gXInputGetState) { logf("input: %s loaded", d); break; }
                }
        }
    }
    uint16_t prevPad = in.pad.buttons;
    in.pad.pressed = 0;
    if (gXInputGetState && (in.pad.connected || now >= gPadRetry)) {
        XPadState st{};
        if (gXInputGetState(0, &st) == 0) {
            if (!in.pad.connected) logf("input: gamepad connected");
            in.pad.connected = true;
            in.pad.lx = stickAxis(st.lx, 0.24f);
            in.pad.ly = stickAxis(st.ly, 0.24f);
            in.pad.rx = stickAxis(st.rx, 0.26f);
            in.pad.ry = stickAxis(st.ry, 0.26f);
            in.pad.lt = st.lt > 30 ? (st.lt - 30) / 225.0f : 0.0f;
            in.pad.rt = st.rt > 30 ? (st.rt - 30) / 225.0f : 0.0f;
            in.pad.buttons = st.buttons;
            in.pad.pressed = (uint16_t)(st.buttons & ~prevPad);
        } else {
            if (in.pad.connected) logf("input: gamepad disconnected");
            in.pad = Input::Pad();
            gPadRetry = now + 2.0;   // polling an empty slot is slow: retry every 2 s
        }
    }
    // joystick (first winmm device)
    uint32_t prevJoy = in.joy.buttons;
    in.joy.pressed = 0;
    if (!gJoyOk && now >= gJoyRetry) {
        gJoyRetry = now + 3.0;
        JOYINFOEX ji{};
        ji.dwSize = sizeof(ji);
        ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(JOYSTICKID1, &ji) == JOYERR_NOERROR && joyGetDevCapsA(JOYSTICKID1, &gJoyCaps, sizeof(gJoyCaps)) == JOYERR_NOERROR) {
            gJoyOk = true;
            logf("input: joystick '%s' (%u axes, %u buttons)", gJoyCaps.szPname, gJoyCaps.wNumAxes, gJoyCaps.wNumButtons);
        }
    }
    if (gJoyOk) {
        JOYINFOEX ji{};
        ji.dwSize = sizeof(ji);
        ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(JOYSTICKID1, &ji) == JOYERR_NOERROR) {
            in.joy.connected = true;
            in.joy.x = joyAxis(ji.dwXpos, gJoyCaps.wXmin, gJoyCaps.wXmax);
            in.joy.y = joyAxis(ji.dwYpos, gJoyCaps.wYmin, gJoyCaps.wYmax);
            in.joy.throttle = (gJoyCaps.wCaps & JOYCAPS_HASZ) ? 1.0f - ((float)ji.dwZpos - gJoyCaps.wZmin) / std::max(1.0f, (float)(gJoyCaps.wZmax - gJoyCaps.wZmin)) : -1.0f;
            in.joy.hasRudder = (gJoyCaps.wCaps & JOYCAPS_HASR) != 0;
            in.joy.rudder = in.joy.hasRudder ? joyAxis(ji.dwRpos, gJoyCaps.wRmin, gJoyCaps.wRmax) : 0.0f;
            in.joy.buttons = ji.dwButtons;
            in.joy.pressed = ji.dwButtons & ~prevJoy;
        } else {
            logf("input: joystick disconnected");
            gJoyOk = false;
            in.joy = Input::Joy();
        }
    }
}

Input gInput;
Renderer* gRenderer = nullptr;
bool gQuit = false;
int gWidth = 1280, gHeight = 720;
bool gFullscreen = false;
ag::Game* gGame = nullptr;
WINDOWPLACEMENT gPrevPlacement = {}; // length set before use
bool gCaptured = false;

void setFullscreen(HWND hwnd, bool on) {
    DWORD style = (DWORD)GetWindowLongPtr(hwnd, GWL_STYLE);
    if (on && !gFullscreen) {
        MONITORINFO mi = {}; mi.cbSize = sizeof(mi);
        if (GetWindowPlacement(hwnd, &gPrevPlacement) && GetMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongPtr(hwnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
            SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
        gFullscreen = true;
    } else if (!on && gFullscreen) {
        SetWindowLongPtr(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &gPrevPlacement);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        gFullscreen = false;
    }
}

void setCapture(HWND hwnd, bool on) {
    if (on == gCaptured) return;
    gCaptured = on;
    if (on) {
        RECT r;
        GetClientRect(hwnd, &r);
        POINT c = {(r.right - r.left) / 2, (r.bottom - r.top) / 2};
        ClientToScreen(hwnd, &c);
        RECT clip = {c.x - 1, c.y - 1, c.x + 1, c.y + 1};
        ClipCursor(&clip);
        while (ShowCursor(FALSE) >= 0) {}
    } else {
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {}
    }
    gInput.mouseCaptured = on;
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE: gQuit = true; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_SIZE:
        gWidth = std::max(1, (int)LOWORD(lp));
        gHeight = std::max(1, (int)HIWORD(lp));
        if (gRenderer && wp != SIZE_MINIMIZED) gRenderer->resize(gWidth, gHeight);
        if (gCaptured) { gCaptured = false; setCapture(hwnd, true); }
        return 0;
    case WM_ACTIVATE:
        gInput.focused = LOWORD(wp) != WA_INACTIVE;
        if (!gInput.focused) { gInput.releaseAll(); setCapture(hwnd, false); }
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        // the fullscreen key is a bindable action handled by the game (it keeps Settings in sync);
        // Alt+Enter is the fixed system shortcut
        if (wp == VK_RETURN && msg == WM_SYSKEYDOWN && (GetKeyState(VK_MENU) & 0x8000) && !(lp & (1 << 30))) {
            gGame->toggleFullscreen();
            return 0;
        }
        if (wp == VK_F4 && (GetKeyState(VK_MENU) & 0x8000)) { gQuit = true; return 0; }
        gInput.keyDown((int)wp);
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP: gInput.keyUp((int)wp); return 0;
    case WM_CHAR: gInput.typed = (uint32_t)wp; return 0;
    case WM_LBUTTONDOWN: gInput.keyDown(1); SetCapture(hwnd); return 0;
    case WM_LBUTTONUP: gInput.keyUp(1); ReleaseCapture(); return 0;
    case WM_RBUTTONDOWN: gInput.keyDown(2); return 0;
    case WM_RBUTTONUP: gInput.keyUp(2); return 0;
    case WM_MBUTTONDOWN: gInput.keyDown(4); return 0;
    case WM_MBUTTONUP: gInput.keyUp(4); return 0;
    case WM_XBUTTONDOWN: gInput.keyDown(HIWORD(wp) == XBUTTON1 ? 5 : 6); return TRUE;
    case WM_XBUTTONUP: gInput.keyUp(HIWORD(wp) == XBUTTON1 ? 5 : 6); return TRUE;
    case WM_MOUSEWHEEL: gInput.wheelNotch(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1); return 0;
    case WM_MOUSEMOVE:
        gInput.mouseX = (float)(short)LOWORD(lp);
        gInput.mouseY = (float)(short)HIWORD(lp);
        return 0;
    case WM_INPUT: {
        RAWINPUT ri;
        UINT size = sizeof(ri);
        if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1 &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            gInput.mouseDX += (float)ri.data.mouse.lLastX;
            gInput.mouseDY += (float)ri.data.mouse.lLastY;
        }
        break;
    }
    default: break;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

std::atomic<bool> gCrashed{false};
LONG WINAPI crashHandler(EXCEPTION_POINTERS* ep) {
    if (gCrashed.exchange(true)) {
        Sleep(5000);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    char msg[256];
    std::snprintf(msg, sizeof(msg), "ArchGame crashed (exception 0x%08lx at %p).\nDetails are in archgame.log.",
                  (unsigned long)ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
    logf("%s", msg);
    logShutdown();
    MessageBoxA(nullptr, msg, "ArchGame", MB_OK | MB_ICONERROR);
    return EXCEPTION_EXECUTE_HANDLER;
}

std::string exeDir() {
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, path, MAX_PATH);
    std::string s(path, n);
    size_t p = s.find_last_of("\\/");
    return p == std::string::npos ? std::string(".") : s.substr(0, p);
}
}  // namespace

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    SetCurrentDirectoryA(exeDir().c_str());
#ifdef SINK_DEV_EDITION
    logInit("archgame_dev.log");
#else
    logInit("archgame.log");
#endif
    SetUnhandledExceptionFilter(crashHandler);
    SetProcessDPIAware();
    // command line: [worldDir] [--dx11 | --dx12 | --raydream]
    std::string worldDir = "world";
    int forcedApi = 0;
    bool devMode = false;  // 0 = show BeamNG-style launcher, 1 = DX11, 2 = DX12 Ultimate Ray Dream
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        char buf[MAX_PATH];
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, buf, MAX_PATH, nullptr, nullptr);
        std::string arg = buf;
        if (arg == "--record-showcase") { if (forcedApi == 0) forcedApi = 1; }
        else if (arg == "--dx11") forcedApi = 1;
        else if (arg == "--dx12" || arg == "--raydream") forcedApi = 2;
        else if (arg == "--dev" || arg == "--dx10") { devMode = true; forcedApi = 1; }
        else if (!arg.empty() && arg[0] != '-') worldDir = arg;
    }
    if (argv) LocalFree(argv);

    bool wantRayDream = false;
#ifdef SINK_DEV_EDITION
    // Default the Development build straight into lightweight DX10 Dev Test Mode (skipped heavy shadows/clouds/AO/FFT/textures, full physics)!
    // Pass --dx11 on the command line if you want full DX11 effects inside the Dev build.
    if (forcedApi == 0) { devMode = true; forcedApi = 1; }
#endif
    if (forcedApi == 0) {
        LaunchChoice choice = showLaunchDialog(inst);
        if (choice.api == LaunchApi::Cancel) {
            logf("SINK launch cancelled by user");
            logShutdown();
            return 0;
        }
        wantRayDream = (choice.api == LaunchApi::DirectX12RayDream);
    } else {
        wantRayDream = (forcedApi == 2);
    }
    logf("SINK %sstarting, world '%s', mode=%s", devMode ? "[Dev Test Mode - DX10] " : "(Ray Dream Update) ", worldDir.c_str(),
         devMode ? "DX10/11 Dev Test (Dry Graphics, Full Physics)" : (wantRayDream ? "DX12 Ultimate (Ray Dream)" : "DX11 (Standard)"));

    WNDCLASSA wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
    wc.hbrBackground = CreateSolidBrush(RGB(12, 16, 22));
    wc.lpszClassName = "ArchGameWindow";
    RegisterClassA(&wc);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int ww = std::min(1600, sw * 4 / 5), wh = std::min(900, sh * 4 / 5);
    RECT r = {0, 0, ww, wh};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
#ifdef SINK_DEV_EDITION
    const char* title = devMode ? "SINK Development [Dev Test Mode - DX10]" : "SINK Development";
#else
    const char* title = devMode ? "SINK [Dev Test Mode - DX10]" : "SINK";
#endif
    HWND hwnd = CreateWindowA("ArchGameWindow", title, WS_OVERLAPPEDWINDOW, (sw - (r.right - r.left)) / 2,
                              (sh - (r.bottom - r.top)) / 2, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!hwnd) { MessageBoxA(nullptr, "Could not create the window.", "SINK", MB_OK | MB_ICONERROR); return 1; }
    RAWINPUTDEVICE rid{0x01, 0x02, 0, hwnd};   // generic desktop mouse
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    ShowWindow(hwnd, SW_SHOW);
    RECT cr;
    GetClientRect(hwnd, &cr);
    gWidth = std::max(1L, cr.right - cr.left);
    gHeight = std::max(1L, cr.bottom - cr.top);

    Game game;
    gGame = &game;
    bool recordShowcase = false;
    {
        int ac2 = 0;
        LPWSTR* av2 = CommandLineToArgvW(GetCommandLineW(), &ac2);
        for (int i = 1; av2 && i < ac2; ++i) {
            char b2[MAX_PATH];
            WideCharToMultiByte(CP_UTF8, 0, av2[i], -1, b2, MAX_PATH, nullptr, nullptr);
            if (std::string(b2) == "--record-showcase") recordShowcase = true;
        }
        if (av2) LocalFree(av2);
    }
    game.setAutoOobe(!recordShowcase);
    game.setRecordShowcase(recordShowcase);
    game.setAutoTutorial(true);   // then straight into the proving ground (tutorial)
#ifdef SINK_DEV_EDITION
    const char* cfgPath = "settings_dev.ini";   // the Development build keeps its own settings
#else
    const char* cfgPath = devMode ? "settings_dev.ini" : "settings.ini";
#endif
#ifdef SINK_DEV_EDITION
    game.setDevContentRoot("dev_maps");   // development content (the destruction laboratory): dev build only
#endif
    game.start(worldDir, cfgPath, false);
    if (devMode) {
        auto& v = game.settings().video;
        v.renderDistance = std::clamp(v.renderDistance, 96, 128);
        v.farDistance = std::min(v.farDistance, 600);
        v.resolutionScale = std::min(v.resolutionScale, 67);
        v.debrisLimit = std::min(v.debrisLimit, 150);
        v.shadowQuality = 0; v.waterQuality = 0; v.cloudQuality = 0; v.smokeQuality = std::min(v.smokeQuality, 1);
        v.ambientOcclusion = 0; v.antiAliasing = 0; v.bloom = 0; v.motionBlur = 0;
        v.weatherQuality = 0; v.textureQuality = 0; v.teardownVfx = 0; v.lightQuality = 0; v.sandQuality = 0;
        v.fpsLimit = 0;
    }
    logf("startup: config loaded, initializing renderer...");
    Renderer renderer;
    std::string err;
    if (!renderer.init(hwnd, gWidth, gHeight, game.settings(), err, wantRayDream, devMode)) {
        logf("renderer init failed: %s", err.c_str());
        MessageBoxA(hwnd, ("Graphics initialisation failed:\n\n" + err + "\n\nThe full compiler output is in archgame.log.").c_str(),
                    "ArchGame", MB_OK | MB_ICONERROR);
        return 1;
    }
    gRenderer = &renderer;
    logf("startup: renderer ready, starting world loader...");
    game.beginLoading();
    if (renderer.rayDreamActive()) SetWindowTextA(hwnd, "SINK - DirectX 12 Ultimate (DXR 1.1)");
    game.setDisabledEffects(renderer.disabledEffects());
    game.setRayTracingAvailable(renderer.rayDreamActive());
    if (game.settings().video.fullscreen) setFullscreen(hwnd, true);
    timeBeginPeriod(1);
    LARGE_INTEGER freq, last, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    double fpsAccum = 0;
    int fpsFrames = 0;
    Simulation* boundSim = nullptr;
    bool messageShown = false;
    while (!gQuit) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) gQuit = true;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (gQuit) break;
        QueryPerformanceCounter(&now);
        double dt = (double)(now.QuadPart - last.QuadPart) / (double)freq.QuadPart;
        last = now;
        if (IsIconic(hwnd)) { Sleep(30); gInput.beginFrame(); continue; }
        pollControllers(gInput, (double)now.QuadPart / (double)freq.QuadPart);
        if (recordShowcase && game.state() == GameState::MainMenu && !renderer.isRecordingShowcase()) {
            game.settings().applyPreset(Preset::Ultra);
            renderer.startShowcaseRecording("data/video/menu_showcase.mp4");
        }
        float stepDt = (recordShowcase && renderer.isRecordingShowcase()) ? (1.0f / 30.0f) : (float)dt;
        game.update(stepDt, gInput, gWidth, gHeight);
        PlatformRequests& req = game.requests();
        if (!req.message.empty() && !messageShown) {
            messageShown = true;
            setCapture(hwnd, false);
            MessageBoxA(hwnd, req.message.c_str(), "ArchGame", MB_OK | MB_ICONERROR);
        }
        if (req.quit) gQuit = true;
        if (!req.screenshot.empty()) {
            renderer.requestScreenshot(req.screenshot);
            req.screenshot.clear();
        }
        if (req.applyVideo) {
            req.applyVideo = false;
            setFullscreen(hwnd, game.settings().video.fullscreen != 0);
        }
        setCapture(hwnd, req.captureMouse);
        if (game.sim() != boundSim) {
            boundSim = game.sim();
            renderer.setWorld(boundSim, boundSim ? &game.props() : nullptr, boundSim ? &game.interiors() : nullptr);
        }
        {
            Game::TextureStats ts;
            ts.tierName = renderer.textureTierName();
            ts.gpuMB = renderer.textureGpuMB();
            ts.pakLoaded = renderer.texturePakLoaded();
            ts.fallback = renderer.texturePakFallback();
            ts.filter = game.settings().video.textureFilter;
            ts.closeUp = game.settings().video.closeUpDetail != 0;
            ts.fadeDist = (float)game.settings().video.textureFadeDist;
            game.setTextureStats(ts);
        }
        renderer.render(game.frame(), game.ui(), game.sim());
        renderer.present();
        if (recordShowcase && game.recordShowcaseDone()) {
            renderer.stopShowcaseRecording();
            gQuit = true;
        }
        game.setRendererStats(renderer.stats());
        game.setRenderTiming(renderer.cpuMs(), renderer.drawCalls());
        gInput.beginFrame();
        // FPS limiter (sleep, then spin the last millisecond)
        int limit = game.settings().video.fpsLimit;
        if (limit > 0) {
            double target = 1.0 / limit;
            for (;;) {
                QueryPerformanceCounter(&now);
                double el = (double)(now.QuadPart - last.QuadPart) / (double)freq.QuadPart;
                if (el >= target) break;
                if (target - el > 0.002) Sleep(1);
            }
        }
        fpsAccum += dt;
        ++fpsFrames;
        if (fpsAccum >= 0.5) {
            game.setFps((float)(fpsFrames / fpsAccum), (float)(fpsAccum * 1000.0 / fpsFrames));
            fpsAccum = 0;
            fpsFrames = 0;
        }
    }
    timeEndPeriod(1);
    setCapture(hwnd, false);
    game.saveSettings();
    renderer.shutdown();
    gRenderer = nullptr;
    logf("ArchGame exit");
    logShutdown();
    return 0;
}
