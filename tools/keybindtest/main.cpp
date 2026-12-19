// Key binding audit (Phase 11).
//   keybindtest <srcDir> [worldDir]
// 1. The default layout: no two actions share a key where both are live (on foot, driving,
//    flying; "everywhere" overlaps all three). Every action has a default key.
// 2. A static scan of the game sources: no gameplay hotkey is read from a literal key code any
//    more (only Esc / Enter / Backspace for text entry and menus).
// 3. Settings migration: an old settings.ini (flight on W/S pitch + Shift/Ctrl throttle, a
//    player key that a new action would also want) loads without clashes, keeps the player's
//    choices, and writes layout_version 2.
// 4. With a world: the real game. F11 goes fullscreen and does NOT start a tsunami (it used to
//    do both); N starts the tsunami; B opens the ICBM map on foot but in an aircraft it is the
//    wheel brake and opens nothing; 7 selects the hose; T opens the console.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <thread>

#include "core/Log.h"
#include "core/Settings.h"
#include "game/Game.h"

using namespace ag;
namespace fs = std::filesystem;

static int fails = 0;
#define CHECK(c, ...)                         \
    do {                                      \
        if (!(c)) {                           \
            std::printf("  FAIL: " __VA_ARGS__); \
            std::printf("\n");                \
            ++fails;                          \
        }                                     \
    } while (0)

static void testDefaults() {
    std::printf("\n[1] default layout: %d actions\n", (int)ACT_COUNT);
    Settings s;
    static const struct { int mask; const char* name; } ctxs[] = {{CTX_FOOT, "on foot"}, {CTX_VEHICLE, "driving"}, {CTX_FLIGHT, "flying"}};
    for (auto& c : ctxs) {
        int live = 0, dup = 0;
        for (int a = 0; a < ACT_COUNT; ++a) {
            if (!(actionContexts(a) & c.mask)) continue;
            ++live;
            for (int b = a + 1; b < ACT_COUNT; ++b)
                if ((actionContexts(b) & c.mask) && s.controls.bind[a] == s.controls.bind[b] && s.controls.bind[a] != 0) {
                    std::printf("  clash %s: %s and %s on %s\n", c.name, actionName(a), actionName(b), keyName(s.controls.bind[a]));
                    ++dup;
                }
        }
        std::printf("  %-8s %2d live actions, %d duplicate keys\n", c.name, live, dup);
        CHECK(dup == 0, "%d duplicate default keys %s", dup, c.name);
    }
    int unbound = 0, clashes = 0;
    for (int a = 0; a < ACT_COUNT; ++a) {
        if (s.controls.bind[a] == 0) { std::printf("  no default key: %s\n", actionName(a)); ++unbound; }
        if (bindingConflict(s.controls.bind, a) >= 0) ++clashes;
        CHECK(actionContexts(a) != 0, "%s has no context", actionName(a));
        CHECK(actionCategory(a) >= 0 && actionCategory(a) < CAT_COUNT, "%s has no category", actionName(a));
        CHECK(std::strcmp(actionId(a), "?") != 0, "action %d has no id", a);
        for (int b = a + 1; b < ACT_COUNT; ++b) CHECK(std::strcmp(actionId(a), actionId(b)) != 0, "duplicate ini id %s", actionId(a));
    }
    CHECK(unbound == 0, "%d actions without a default key", unbound);
    CHECK(clashes == 0, "bindingConflict() reports %d clashes on the defaults", clashes);
    int perCat[CAT_COUNT] = {};
    for (int a = 0; a < ACT_COUNT; ++a) perCat[actionCategory(a)]++;
    std::printf("  categories:");
    for (int c = 0; c < CAT_COUNT; ++c) std::printf("  %s %d", categoryName(c), perCat[c]);
    std::printf("\n");
    // the keys the spec names
    CHECK(s.controls.bind[ACT_STORM] == 113 && s.controls.bind[ACT_DEBUG_OVERLAY] == 114 && s.controls.bind[ACT_SCREENSHOT] == 123 &&
              s.controls.bind[ACT_CONSOLE] == 0xBF && s.controls.bind[ACT_OBJECTIVES] == 'J' && s.controls.bind[ACT_TOOL7] == '7',
          "named keys moved");
    CHECK(s.controls.bind[ACT_THROTTLE_UP] == 'W' && s.controls.bind[ACT_THROTTLE_DOWN] == 'S' && s.controls.bind[ACT_ROLL_LEFT] == 'A' &&
              s.controls.bind[ACT_ROLL_RIGHT] == 'D' && s.controls.bind[ACT_YAW_LEFT] == 'Q' && s.controls.bind[ACT_YAW_RIGHT] == 'E',
          "flight layout is not W/S throttle, A/D bank, Q/E yaw");
}

static void testSourceScan(const std::string& src) {
    std::printf("\n[2] source scan: hotkeys read from literal key codes\n");
    std::regex lit(R"(in\.(pressed|down|released)\[\s*(0x[0-9A-Fa-f]+|\d+|'.')\s*\])");
    int files = 0, literal = 0, allowed = 0;
    for (const char* dir : {"/game", "/ui"}) {
        for (auto& e : fs::directory_iterator(src + dir)) {
            if (e.path().extension() != ".cpp") continue;
            ++files;
            std::ifstream f(e.path());
            std::string line;
            int ln = 0;
            while (std::getline(f, line)) {
                ++ln;
                for (std::sregex_iterator it(line.begin(), line.end(), lit), end; it != end; ++it) {
                    std::string k = (*it)[2];
                    int code = k[0] == '\'' ? k[1] : (int)std::strtol(k.c_str(), nullptr, 0);
                    // Esc / Enter / Backspace (menus, text entry) and the left mouse button (UI clicks)
                    // Ui.cpp also owns the fixed menu-navigation keys: arrows, Tab / Shift+Tab, Space (activate)
                    const bool inUi = e.path().filename() == "Ui.cpp";
                    bool ui = code == 27 || code == 13 || code == 8 ||
                              (inUi && (code == 1 || (code >= 0x25 && code <= 0x28) || code == 0x09 || code == 0x10 || code == 0x20));
                    if (ui) { ++allowed; continue; }
                    ++literal;
                    std::printf("  %s:%d  %s\n", e.path().filename().string().c_str(), ln, (*it)[0].str().c_str());
                }
            }
        }
    }
    std::printf("  %d files scanned: %d literal gameplay hotkeys, %d UI keys (Esc / Enter / Backspace / UI click / menu navigation)\n", files, literal, allowed);
    CHECK(files >= 20, "source directory not found (%d files)", files);
    CHECK(literal == 0, "%d hotkeys bypass the binding table", literal);
}

static void testMigration() {
    std::printf("\n[3] migration of an old settings.ini\n");
    {
        std::ofstream f("keybindtest_old.ini");
        f << "[Controls]\nsensitivity = 61\n"
             "bind_forward = W\nbind_back = S\nbind_fly = T\n"   // the player put fly mode on T (the new console key)
             "bind_pitch_up = S\nbind_pitch_down = W\nbind_throttle_up = Shift\nbind_throttle_down = Ctrl\n"
             "bind_roll_left = A\nbind_roll_right = D\nbind_trim_up = Down\nbind_trim_down = Up\n"
             "bind_wheel_brake = B\nbind_screenshot = F12\nbind_storm = F2\n";
    }
    Settings s;
    s.load("keybindtest_old.ini");
    const auto& b = s.controls.bind;
    std::printf("  fly %s, console %s, throttle %s/%s, pitch %s/%s, trim %s/%s, wheel brake %s, ICBM %s\n", keyName(b[ACT_FLY]),
                keyName(b[ACT_CONSOLE]), keyName(b[ACT_THROTTLE_UP]), keyName(b[ACT_THROTTLE_DOWN]), keyName(b[ACT_PITCH_UP]),
                keyName(b[ACT_PITCH_DOWN]), keyName(b[ACT_TRIM_UP]), keyName(b[ACT_TRIM_DOWN]), keyName(b[ACT_WHEEL_BRAKE]), keyName(b[ACT_ICBM]));
    std::printf("  note: %s\n", s.controls.migrationNote.c_str());
    CHECK(s.controls.sensitivity == 61, "other settings lost");
    CHECK(b[ACT_FLY] == 'T', "the player's own key was taken away");
    CHECK(b[ACT_CONSOLE] == 0xBF && b[ACT_CONSOLE_SLASH] == 0, "the new console default steals the player's T");
    CHECK(b[ACT_THROTTLE_UP] == 'W' && b[ACT_THROTTLE_DOWN] == 'S' && b[ACT_PITCH_UP] == 40 && b[ACT_PITCH_DOWN] == 38,
          "old flight defaults not moved to the new layout");
    CHECK(b[ACT_TRIM_UP] == 33 && b[ACT_TRIM_DOWN] == 34, "trim not moved off the arrows");
    int clashes = 0;
    for (int a = 0; a < ACT_COUNT; ++a) clashes += bindingConflict(b, a) >= 0;
    CHECK(clashes == 0, "%d clashes after migration", clashes);
    CHECK(!s.controls.migrationNote.empty(), "no note for the player");
    s.save("keybindtest_new.ini");
    std::ifstream f("keybindtest_new.ini");
    std::stringstream ss;
    ss << f.rdbuf();
    CHECK(ss.str().find("layout_version = 3") != std::string::npos, "layout_version not written");
    Settings r;
    r.load("keybindtest_new.ini");
    CHECK(r.controls.bind == s.controls.bind, "bindings change on a second load");
    CHECK(r.controls.migrationNote.empty(), "a current settings.ini is migrated again: %s", r.controls.migrationNote.c_str());
    // a custom binding at layout 2 that is still on an old default is left alone
    {
        std::ofstream g("keybindtest_v2.ini");
        g << "[Controls]\nlayout_version = 2\nbind_throttle_up = Shift\nbind_throttle_down = Ctrl\n";
    }
    Settings v;
    v.load("keybindtest_v2.ini");
    CHECK(v.controls.bind[ACT_THROTTLE_UP] == 16 && v.controls.bind[ACT_THROTTLE_DOWN] == 17, "a current player choice was migrated");
    std::printf("  round trip identical, current settings untouched\n");
}

static void testGame(const std::string& world) {
    std::printf("\n[4] the real game\n");
    Game g;
    g.start(world, "keybindtest_settings.ini");
    Input in;
    auto frame = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.update(1.0f / 60.0f, in, 1280, 720);
            in.beginFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    auto tap = [&](int k) { in.keyDown(k); frame(1); in.keyUp(k); frame(2); };
    double t0 = nowSeconds();
    while (g.state() == GameState::Loading && nowSeconds() - t0 < 600) frame(1);
    frame(20);
    float bx, by;
    if (!g.menuButtonCentre("sandbox", bx, by)) { std::printf("  FAIL: no sandbox button\n"); ++fails; return; }
    in.mouseX = bx; in.mouseY = by;
    tap(1);
    t0 = nowSeconds();
    while (g.state() != GameState::Playing && nowSeconds() - t0 < 90) frame(1);
    CHECK(g.state() == GameState::Playing, "not playing");
    frame(30);
    int fs0 = g.settings().video.fullscreen;
    tap(122);   // F11
    frame(5);
    bool waveF11 = g.sim()->waterSim().stats().surgeTimeLeft > 0;
    std::printf("  F11: fullscreen %d -> %d, tsunami %s\n", fs0, g.settings().video.fullscreen, waveF11 ? "STARTED" : "no");
    CHECK(g.settings().video.fullscreen != fs0 && g.requests().applyVideo, "F11 did not toggle fullscreen");
    CHECK(!waveF11, "F11 still launches a tsunami");
    g.requests().applyVideo = false;
    tap(122);
    tap('N');
    frame(5);
    bool waveN = g.sim()->waterSim().stats().surgeTimeLeft > 0;
    std::printf("  N: tsunami %s\n", waveN ? "started" : "NOT started");
    CHECK(waveN, "the tsunami key does nothing");
    g.sim()->waterSim().clearAll();
    tap('7');
    std::printf("  7: tool %d (hose = 6)\n", (int)g.tool());
    CHECK((int)g.tool() == 6, "7 does not select the water hose");
    tap('B');
    bool mapFoot = g.tacticalMapOpen();
    tap(27);
    std::printf("  B on foot: ICBM map %s\n", mapFoot ? "opens" : "closed");
    CHECK(mapFoot, "B does not open the ICBM map on foot");
    tap('T');
    bool console = g.consoleOpen();
    tap(27);
    CHECK(console, "T does not open the console");
    // into an aircraft: B is the wheel brake there
    if (!g.planes().empty()) {
        g.player().teleport(g.planes()[0].fm.pos + Vec3(3, 0, 0));
        frame(2);
        bool entered = g.enterPlane(0);
        frame(10);
        in.keyDown('B');
        frame(20);
        bool mapAir = g.tacticalMapOpen();
        float brake = g.planes()[0].in.brake;
        in.keyUp('B');
        frame(2);
        std::printf("  B in the aircraft: entered %d, map %s, wheel brake %.1f\n", (int)entered, mapAir ? "OPENS" : "stays closed", brake);
        CHECK(entered && g.flyingPlane() == 0, "could not board the aircraft");
        CHECK(!mapAir, "B in flight still opens the ICBM map");
        CHECK(brake > 0.5f, "B is not the wheel brake in flight");
        tap('M');
        CHECK(!g.tacticalMapOpen(), "M in flight opened the tactical map (it switches mouse aim / manual)");
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: keybindtest <srcDir> [worldDir]\n"); return 2; }
    logInit("keybindtest.log");
    testDefaults();
    testSourceScan(argv[1]);
    testMigration();
    if (argc > 2) testGame(argv[2]);
    std::printf("\n%s (%d failures)\n", fails ? "FAILED" : "PASSED", fails);
    return fails ? 1 : 0;
}
