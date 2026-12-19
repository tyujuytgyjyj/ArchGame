// Weather, storm, rain, wetness and lightning tests (headless, deterministic seeds).
//   weathertest <worldDir>
// Part A uses the WeatherSystem alone (hours of simulated weather in seconds); part B runs the
// real Game: F2 / F12 bindings, the storm through the actual key path, rain feeding the water
// simulation, a lightning strike breaking and igniting voxels, thunder delayed by distance / 343,
// and the main-menu showcase (vehicles hidden, staged demolition undone).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

#include "audio/Audio.h"
#include "core/Log.h"
#include "core/Settings.h"
#include "game/Game.h"
#include "game/WeatherSystem.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

using namespace ag;

static int g_fails = 0;
#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            std::printf("  FAIL: " __VA_ARGS__);          \
            std::printf("\n");                            \
            ++g_fails;                                    \
        }                                                 \
    } while (0)

static void testCycle() {
    std::printf("\n[A1] natural weather cycle: 8 simulated hours, seed 1234\n");
    WeatherSystem w;
    w.reset(1234, 0.42f);
    double inState[(int)WeatherState::Count] = {};
    int transitions = 0, storms = 0;
    WeatherState last = w.out().state;
    float maxRainOutsideRainStates = 0;
    const float dt = 0.5f;
    for (int i = 0; i < (int)(8 * 3600 / dt); ++i) {
        w.update(dt, true, 0.42f, Vec3(), nullptr);
        const WeatherOutputs& o = w.out();
        inState[(int)o.state] += dt;
        if (o.state != last) {
            ++transitions;
            if (o.state == WeatherState::Storm) ++storms;
            last = o.state;
        }
        if (o.state == WeatherState::Clear && o.timeInState > 240) maxRainOutsideRainStates = std::max(maxRainOutsideRainStates, o.rain);
        w.strikes().clear();
    }
    double total = 8 * 3600.0;
    static const char* names[6] = {"clear", "overcast", "drizzle", "storm", "clearing", "sunshower"};
    std::printf("  time share:");
    for (int s = 0; s < 6; ++s) std::printf("  %s %.0f%%", names[s], 100.0 * inState[s] / total);
    std::printf("\n  transitions %d, storms %d, lightning strikes %llu\n", transitions, storms, (unsigned long long)w.strikeCount());
    for (int s = 0; s < 5; ++s) CHECK(inState[s] > 0, "state %s never happened", names[s]);
    CHECK(inState[(int)WeatherState::Clear] / total >= 0.25, "fair weather under 25%% of the time");
    CHECK(inState[(int)WeatherState::Storm] / total >= 0.03 && inState[(int)WeatherState::Storm] / total <= 0.35,
          "storm share %.0f%% outside 3..35%%", 100.0 * inState[(int)WeatherState::Storm] / total);
    CHECK(transitions >= 8, "only %d transitions", transitions);
    CHECK(storms >= 1, "no thunderstorm in 8 hours");
    CHECK(w.strikeCount() >= 5, "only %llu strikes", (unsigned long long)w.strikeCount());
    CHECK(maxRainOutsideRainStates < 0.02f, "rain %.3f in settled clear weather", maxRainOutsideRainStates);
    // determinism
    WeatherSystem a, b;
    a.reset(77, 0.3f);
    b.reset(77, 0.3f);
    for (int i = 0; i < 20000; ++i) {
        a.update(0.25f, true, 0.3f, Vec3(10, 0, 5), nullptr);
        b.update(0.25f, true, 0.3f, Vec3(10, 0, 5), nullptr);
        a.strikes().clear();
        b.strikes().clear();
    }
    CHECK(a.out().rain == b.out().rain && a.out().coverage == b.out().coverage && a.strikeCount() == b.strikeCount(),
          "same seed gave different weather");
    std::printf("  determinism: rain %.4f / %.4f, strikes %llu / %llu\n", a.out().rain, b.out().rain, (unsigned long long)a.strikeCount(),
                (unsigned long long)b.strikeCount());
}

static void testStormToggle() {
    std::printf("\n[A2] F2 storm: full strength in about 2 s, clears gradually\n");
    WeatherSystem w;
    w.reset(5, 0.3f);
    for (int i = 0; i < 60; ++i) w.update(0.05f, true, 0.3f, Vec3(), nullptr);
    w.toggleStorm();
    float t = 0;
    float tFull = -1;
    for (int i = 0; i < 200; ++i) {
        w.update(0.05f, true, 0.3f, Vec3(), nullptr);
        t += 0.05f;
        if (tFull < 0 && w.out().storm >= 0.85f && w.out().rain >= 0.85f && w.out().coverage >= 0.95f) tFull = t;
        w.strikes().clear();
    }
    std::printf("  storm >= 85%% after %.2f s (storm %.2f rain %.2f cover %.2f, %.0f mm/h)\n", tFull, w.out().storm, w.out().rain,
                w.out().coverage, w.out().rainMmH);
    CHECK(tFull > 0 && tFull <= 3.0f, "storm took %.2f s", tFull);
    CHECK(w.out().manualStorm, "manual storm flag");
    CHECK(w.out().rainMmH > 40.0f, "violent storm should be > 40 mm/h, is %.1f", w.out().rainMmH);
    uint64_t strikes = w.strikeCount();
    CHECK(strikes >= 1, "no lightning within 10 s of the F2 storm");
    float rain0 = w.out().rain;
    w.toggleStorm();
    for (int i = 0; i < 20; ++i) w.update(0.05f, true, 0.3f, Vec3(), nullptr);
    float rain1 = w.out().rain;
    for (int i = 0; i < 2400; ++i) { w.update(0.05f, true, 0.3f, Vec3(), nullptr); w.strikes().clear(); }
    float rain120 = w.out().rain;
    std::printf("  after the second press: rain %.2f -> %.2f (1 s) -> %.3f (120 s), state %s\n", rain0, rain1, rain120,
                weatherStateName(w.out().state));
    CHECK(rain1 > 0.5f, "rain stopped abruptly (%.2f after 1 s)", rain1);
    CHECK(rain120 < 0.05f, "still raining after 2 minutes (%.2f)", rain120);
    CHECK(!w.out().manualStorm, "manual storm flag still set");
}

static void testWetness() {
    std::printf("\n[A3] surface wetness and puddles\n");
    WeatherSystem w;
    w.reset(9, 0.3f);
    w.forceRain(2);
    float wet60 = 0;
    for (int i = 0; i < 2400; ++i) {
        w.update(0.1f, true, 0.3f, Vec3(), nullptr);
        w.strikes().clear();
        if (i == 600) wet60 = w.out().wetness;
    }
    float wet240 = w.out().wetness, pud240 = w.out().puddles;
    w.forceRain(0);
    float wetAfter60 = 0;
    for (int i = 0; i < 12000; ++i) {
        w.update(0.1f, true, 0.3f, Vec3(), nullptr);
        w.strikes().clear();
        if (i == 600) wetAfter60 = w.out().wetness;
    }
    float wetAfter20m = w.out().wetness;
    std::printf("  heavy rain: wetness %.2f after 60 s, %.2f after 240 s, puddles %.2f\n", wet60, wet240, pud240);
    std::printf("  rain stops: wetness %.2f after 60 s, %.2f after 20 min, puddles %.2f\n", wetAfter60, wetAfter20m, w.out().puddles);
    CHECK(wet60 > 0.8f, "wetness only %.2f after a minute of heavy rain", wet60);
    CHECK(pud240 > 0.5f, "puddles only %.2f after 4 minutes", pud240);
    CHECK(wetAfter60 > 0.8f, "dried too fast (%.2f a minute after the rain)", wetAfter60);
    CHECK(wetAfter20m < 0.05f, "never dries (%.2f after 20 minutes)", wetAfter20m);
}

static void testBolt() {
    std::printf("\n[A4] lightning channel and flash pulses\n");
    WeatherSystem w;
    w.reset(21, 0.3f);
    w.toggleStorm();
    for (int i = 0; i < 80; ++i) { w.update(0.05f, true, 0.3f, Vec3(), nullptr); w.strikes().clear(); }
    Vec3 at(150, 0, 80);
    bool ok = w.requestStrike(nullptr, &at);
    CHECK(ok, "strike refused during a storm");
    CHECK(!w.bolts().empty(), "no bolt");
    if (w.bolts().empty()) return;
    const Bolt& b = w.bolts().back();
    int stem = 0, thin = 0;
    float minY = 1e9f, maxY = -1e9f;
    for (const BoltSegment& s : b.segments) {
        (s.width > 0.9f ? stem : thin)++;
        minY = std::min({minY, s.a.y, s.b.y});
        maxY = std::max({maxY, s.a.y, s.b.y});
    }
    // count separate brightness peaks over the first 0.4 s
    int peaks = 0;
    float prev = 0, prev2 = 0, lastPeakT = 0;
    for (float t = 0; t < 0.45f; t += 0.002f) {
        float v = b.brightness(t);
        if (prev > prev2 && prev > v && prev > 0.3f) { ++peaks; lastPeakT = t; }
        prev2 = prev;
        prev = v;
    }
    std::printf("  %d segments (%d stem, %d branch), y %.0f..%.0f m, %d flash pulses, last at %.3f s\n", (int)b.segments.size(), stem,
                thin, minY, maxY, peaks, lastPeakT);
    CHECK(stem >= 128, "stem too coarse");
    CHECK(thin >= 100, "no branching");
    CHECK(minY <= at.y + 1.0f && maxY > 1000.0f, "channel does not reach from the cloud base to the ground");
    CHECK(peaks >= 2 && peaks <= 3, "%d flash pulses", peaks);
    CHECK(lastPeakT >= 0.14f && lastPeakT <= 0.36f, "pulses span %.3f s", lastPeakT);
}

static void testThunderDelay() {
    std::printf("\n[A5] thunder starts distance / 343 m/s after the flash\n");
    for (float d : {150.0f, 1200.0f}) {
        Audio a;
        a.setListener(Vec3(), Vec3(0, 0, -1), Vec3(0, 1, 0));
        a.setVolumes(1, 1, 1, 1);
        StrikeEvent e;
        e.point = Vec3(d, 0, 0);
        e.distance = d;
        e.thunderDelay = d / 343.0f;
        uint32_t id = playThunder(a, e);
        float delay = a.voiceDelay(id);
        // mix up to 10 ms before the delay: silence; then the first 0.8 s of the thunder
        // (a distant roll swells in over a few hundred ms, a near crack is instant)
        int before = (int)((e.thunderDelay - 0.01f) * Audio::kRate);
        std::vector<float> buf(2 * 4096);
        int done = 0;
        float peakBefore = 0;
        while (done < before) {
            int n = std::min(4096, before - done);
            a.mix(buf.data(), n);
            for (int i = 0; i < n * 2; ++i) peakBefore = std::max(peakBefore, std::fabs(buf[i]));
            done += n;
        }
        float peakAfter = 0;
        for (int left = (int)(0.81f * Audio::kRate); left > 0;) {
            int n = std::min(4096, left);
            a.mix(buf.data(), n);
            for (int i = 0; i < n * 2; ++i) peakAfter = std::max(peakAfter, std::fabs(buf[i]));
            left -= n;
        }
        std::printf("  %5.0f m: scheduled %.3f s (expected %.3f), peak before %.5f, after %.4f, %s\n", d, delay, e.thunderDelay, peakBefore,
                    peakAfter, d < 320 ? "crack" : "roll");
        CHECK(id != 0, "thunder not played");
        CHECK(std::fabs(delay - d / 343.0f) < 0.001f, "delay %.4f vs %.4f", delay, d / 343.0f);
        CHECK(peakBefore == 0.0f, "sound before the delay");
        CHECK(peakAfter > 1e-4f, "no sound after the delay");
    }
}

static void testSunshower() {
    std::printf("\n[A6] sunshower: rain decoupled from cloud cover\n");
    // forced (/sunshower)
    WeatherSystem w;
    w.reset(31, 0.3f);
    for (int i = 0; i < 200; ++i) w.update(0.05f, true, 0.3f, Vec3(), nullptr);
    w.toggleSunshower();
    float maxCover = 0, maxStorm = 0;
    for (int i = 0; i < 1200; ++i) {   // 60 s
        w.update(0.05f, true, 0.3f, Vec3(), nullptr);
        if (i > 400) { maxCover = std::max(maxCover, w.out().coverage); maxStorm = std::max(maxStorm, w.out().storm); }
    }
    const WeatherOutputs& o = w.out();
    // the sun factor the game applies (WeatherGame::applyWeatherLighting)
    float overcast = std::clamp((o.coverage - 0.65f) / 0.35f, 0.0f, 1.0f);
    float sunKeep = (1.0f - 0.55f * overcast) * (1.0f - 0.9f * o.storm);
    std::printf("  /sunshower after 60 s: state %s, rain %.2f (%.1f mm/h), cover %.2f (max %.2f), storm %.2f, sun kept %.0f %%, "
                "sunshower %.2f, fog %.2f, wetness %.2f, strikes %llu\n",
                weatherStateName(o.state), o.rain, o.rainMmH, o.coverage, maxCover, o.storm, sunKeep * 100, o.sunshower, o.fog, o.wetness,
                (unsigned long long)w.strikeCount());
    CHECK(o.state == WeatherState::Sunshower, "not in the sunshower state");
    CHECK(o.rain >= 0.45f && o.rain <= 0.65f, "sunshower rain %.2f outside 0.45..0.65", o.rain);
    CHECK(maxCover <= 0.35f, "cloud cover %.2f > 0.35 during the sunshower", maxCover);
    CHECK(maxStorm < 0.01f && sunKeep > 0.99f, "the sun is dimmed (%.0f %%)", sunKeep * 100);
    CHECK(o.sunshower > 0.8f, "sunshower output %.2f", o.sunshower);
    CHECK(o.fog < 0.2f, "grey rain fog %.2f in sunshine", o.fog);
    CHECK(o.wetness > 0.7f, "streets not wet (%.2f)", o.wetness);
    CHECK(w.strikeCount() == 0, "lightning from a sunny sky");
    w.toggleSunshower();
    for (int i = 0; i < 1200; ++i) w.update(0.05f, true, 0.3f, Vec3(), nullptr);
    std::printf("  second /sunshower: rain %.3f after 60 s, state %s\n", w.out().rain, weatherStateName(w.out().state));
    CHECK(w.out().rain < 0.05f && !w.sunshowerForced(), "the sunshower does not stop");
    // natural: rare transitions in the random cycle (48 simulated hours, three seeds)
    double share = 0, total = 0;
    int entries = 0;
    float rainIn = 0, coverIn = 1;
    for (uint32_t seed : {11u, 222u, 3333u}) {
        WeatherSystem n;
        n.reset(seed, 0.3f);
        WeatherState last = n.out().state;
        for (int i = 0; i < 48 * 3600; ++i) {
            n.update(1.0f, true, 0.3f, Vec3(), nullptr);
            n.strikes().clear();
            const WeatherOutputs& q = n.out();
            if (q.state == WeatherState::Sunshower) {
                share += 1;
                if (q.timeInState > 40) { rainIn = std::max(rainIn, q.rain); coverIn = std::min(coverIn, q.coverage); }
            }
            if (q.state != last && q.state == WeatherState::Sunshower) ++entries;
            last = q.state;
            total += 1;
        }
    }
    std::printf("  natural cycle, 3 x 48 h: %d sunshowers, %.1f %% of the time, peak rain %.2f, cover down to %.2f\n", entries,
                100.0 * share / total, rainIn, coverIn);
    CHECK(entries >= 2, "the random cycle never produces a sunshower");
    CHECK(share / total < 0.06, "sunshowers are not rare (%.1f %%)", 100.0 * share / total);
    CHECK(rainIn >= 0.4f, "natural sunshower without real rain");
}

static void testSettings() {
    std::printf("\n[B1] key bindings: F2 storm, F12 screenshot, old settings.ini migrated\n");
    Settings s;
    CHECK(s.controls.bind[ACT_STORM] == 113, "storm not on F2");
    CHECK(s.controls.bind[ACT_SCREENSHOT] == 123, "screenshot not on F12");
    {
        std::ofstream f("weathertest_old.ini");
        f << "[Controls]\nbind_screenshot = F2\n";
    }
    Settings o;
    o.load("weathertest_old.ini");
    std::printf("  defaults: storm %s, screenshot %s; old ini: storm %s, screenshot %s\n", keyName(s.controls.bind[ACT_STORM]),
                keyName(s.controls.bind[ACT_SCREENSHOT]), keyName(o.controls.bind[ACT_STORM]), keyName(o.controls.bind[ACT_SCREENSHOT]));
    CHECK(o.controls.bind[ACT_SCREENSHOT] == 123 && o.controls.bind[ACT_STORM] == 113, "old ini not migrated");
    CHECK(s.video.preset == (int)Preset::Low && s.video.weatherQuality == 0, "Low preset must stay the default");
    CHECK(s.gameplay.dynamicWeather == 1, "dynamic weather should default on");
}

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: weathertest <worldDir>\n"); return 2; }
    logInit("weathertest.log");
    double t0 = nowSeconds();
    testCycle();
    testStormToggle();
    testWetness();
    testBolt();
    testThunderDelay();
    testSunshower();
    testSettings();

    std::printf("\n[B2] the real game: menu showcase, F2 storm, rain into the water simulation, a strike\n");
    Game g;
    g.start(argv[1], "weathertest_settings.ini");
    Input in;
    auto frame = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.update(1.0f / 60.0f, in, 1280, 720);
            in.beginFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    };
    double l0 = nowSeconds();
    while (g.state() == GameState::Loading && nowSeconds() - l0 < 600) frame(1);
    CHECK(g.state() == GameState::MainMenu, "not in the main menu after loading");
    frame(30);
    // the menu: vehicles hidden, the showcase running
    {
        bool hidden = g.vehiclesHiddenForMenu();
        int vehicleProps = 0;
        const auto& tm = g.sim()->data().propTemplates;
        auto isVehicle = [&](uint16_t t) {
            const std::string& n = tm[t].name;
            for (const char* p : {"sedan_", "suv_", "pickup_", "van_", "taxi_", "police_", "yacht_"})
                if (n.compare(0, std::strlen(p), p) == 0) return true;
            return n == "bus";
        };
        int shotsSeen[4] = {0, 0, 0, 0};
        bool demolitionSeen = false;
        int restoredEdits = -1;
        const int baseEdits = g.sim()->voxels().stats().editedChunksStored;
        int building = -1;
        for (int k = 0; k < 60 * 120 && !(shotsSeen[0] && shotsSeen[1] && shotsSeen[3] && restoredEdits >= 0); ++k) {
            frame(1);
            for (const PropDraw& pd : g.frame().props) vehicleProps += isVehicle(pd.templateId) ? 1 : 0;
            int s = g.menuShot();
            if (s >= 0 && s < 4) shotsSeen[s] = 1;
            if (g.sim()->destruction().stats().voxelsRemoved > 0) demolitionSeen = true;
            if (g.showcaseDemolitionPending()) building = g.showcaseBuilding();
            if (demolitionSeen && s >= 2 && !g.showcaseDemolitionPending() && restoredEdits < 0 && building >= 0) {
                const world::Building& b = g.sim()->data().buildings[building];
                bool left = g.sim()->voxels().hasEdits((int)std::floor((b.x0 - 60) / VS), (int)std::floor((b.z0 - 60) / VS),
                                                       (int)std::floor((b.x1 + 60) / VS), (int)std::floor((b.z1 + 60) / VS));
                restoredEdits = left ? 1 : 0;
                int now = g.sim()->voxels().stats().editedChunksStored;
                std::printf("  edited chunks stored: %d before the menu, %d after the restore\n", baseEdits, now);
                CHECK(now == baseEdits, "the menu left %d edited chunks in the world", now - baseEdits);
            }
        }
        std::printf("  menu: vehicles hidden %d, vehicle props drawn %d, shots seen %d%d%d%d, demolition %s, edits left on the building %d\n",
                    (int)hidden, vehicleProps, shotsSeen[0], shotsSeen[1], shotsSeen[2], shotsSeen[3], demolitionSeen ? "yes" : "no",
                    restoredEdits);
        CHECK(hidden, "vehicles not hidden in the main menu");
        CHECK(vehicleProps == 0, "%d vehicle props drawn behind the menu", vehicleProps);
        CHECK(shotsSeen[0] && shotsSeen[1] && shotsSeen[3], "showcase did not cycle through its shots");
        CHECK(demolitionSeen, "the staged demolition did not happen");
        CHECK(restoredEdits == 0, "demolition not undone (edits left: %d)", restoredEdits);
    }
    CHECK(g.sim()->waterSim().rainIntensity() == 0.0f, "menu rain is filling the water simulation");
    // play
    float bx, by;
    if (!g.menuButtonCentre("sandbox", bx, by)) { std::printf("  FAIL: no Sandbox button\n"); return 1; }
    in.mouseX = bx; in.mouseY = by;
    in.keyDown(1); frame(1); in.keyUp(1); frame(1);
    double w0 = nowSeconds();
    while (g.state() != GameState::Playing && nowSeconds() - w0 < 90) frame(1);
    CHECK(g.state() == GameState::Playing, "did not reach Playing");
    CHECK(!g.vehiclesHiddenForMenu(), "vehicles still hidden in game");
    frame(30);
    // F2 through the real input path
    float vol0 = g.sim()->waterSim().stats().totalVolumeM3;
    in.keyDown(113); frame(1); in.keyUp(113);
    frame(150);   // 2.5 s
    const WeatherOutputs& wo = g.weather().out();
    std::printf("  F2: storm %.2f, rain %.2f (%.0f mm/h), water sim rain %.2f, manual %d\n", wo.storm, wo.rain, wo.rainMmH,
                g.sim()->waterSim().rainIntensity(), (int)wo.manualStorm);
    CHECK(wo.manualStorm && wo.storm > 0.85f && wo.rain > 0.85f, "F2 did not bring the storm");
    CHECK(std::fabs(g.sim()->waterSim().rainIntensity() - wo.rain) < 0.02f, "rain not fed to the water simulation");
    frame(60 * 30);
    float vol30 = g.sim()->waterSim().stats().totalVolumeM3;
    std::printf("  water volume around the player: %.1f m3 -> %.1f m3 after 30 s of storm, wetness %.2f\n", vol0, vol30, g.weather().out().wetness);
    CHECK(vol30 > vol0 + 1.0f, "storm rain did not add water");
    CHECK(g.weather().out().wetness > 0.5f, "surfaces not wet after 30 s of storm");
    // a strike on a roof near the player: voxels broken (a patch, not a crater), fire if flammable
    {
        Simulation& S = *g.sim();
        Vec3 p = g.player().feet();
        const world::Building* best = nullptr;
        float bestD = 1e9f;
        for (const world::Building& b : S.data().buildings) {
            float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
            float d = std::hypot(cx - p.x, cz - p.z);
            if (d < bestD && d > 20.0f && b.topY - b.baseY > 6.0f) { bestD = d; best = &b; }
        }
        CHECK(best != nullptr, "no building near the spawn");
        if (best) {
            S.voxels().loadAround(Vec3((best->x0 + best->x1) * 0.5f, best->baseY, (best->z0 + best->z1) * 0.5f), 48.0f);
            StrikeEvent e;
            e.point = Vec3((best->x0 + best->x1) * 0.5f, best->topY, (best->z0 + best->z1) * 0.5f);
            e.distance = length(e.point - g.player().eye());
            e.thunderDelay = e.distance / 343.0f;
            e.onStructure = true;
            // a wooden roof deck (about 4 x 4 m) where it lands, so the fire part is tested too
            VoxelHit h = S.voxels().raycast(e.point + Vec3(0, 30, 0), Vec3(0, -1, 0), 90.0f);
            uint8_t wood = 0;
            for (int i = 1; i < 256 && !wood; ++i)
                if (S.data().materialOf((uint8_t)i).name == "wood") wood = (uint8_t)i;
            if (h.hit && wood)
                for (int dz = -8; dz <= 8; ++dz)
                    for (int dx = -8; dx <= 8; ++dx) S.voxels().set(h.x + dx, h.y + 1, h.z + dz, wood);
            uint64_t before = S.destruction().stats().voxelsRemoved;
            StrikeResult r = applyStrike(S, e);
            uint64_t after = S.destruction().stats().voxelsRemoved;
            std::printf("  strike on building %u (%.0f m tall) at %.0f m: %d voxels removed (stats %llu), fire %s, thunder in %.2f s\n",
                        best->id, best->topY - best->baseY, e.distance, r.removed, (unsigned long long)(after - before),
                        r.ignited ? "yes" : "no", e.thunderDelay);
            CHECK(r.loaded, "strike area not loaded");
            CHECK(r.removed >= 20 && r.removed <= 2500, "strike removed %d voxels (expected a 2 m patch)", r.removed);
            CHECK(r.ignited, "no fire at the strike point (wood bed present: %d)", (int)wood);
        }
        // the game's own strike path: flash, strike distance, thunder voice
        bool req = g.weather().requestStrike(&S.data());
        frame(3);
        std::printf("  game strike: requested %d, flash %.2f, last strike %.0f m\n", (int)req, g.frame().weather.flash, g.lastStrikeDistance());
        CHECK(req && g.lastStrikeDistance() >= 0, "game did not process a strike");
        CHECK(g.frame().weather.flash > 0.01f && !g.frame().weather.bolts.empty(), "no flash / bolt in the frame data");
    }
    // F2 again: clears
    in.keyDown(113); frame(1); in.keyUp(113);
    frame(60 * 5);
    std::printf("  second F2: rain %.2f after 5 s, state %s\n", g.weather().out().rain, weatherStateName(g.weather().out().state));
    CHECK(!g.weather().out().manualStorm, "second F2 did not end the storm");
    // /sunshower typed into the console (T), at golden hour (the default time of day)
    {
        auto type = [&](const char* text) {
            in.keyDown('T'); frame(1); in.keyUp('T'); frame(1);
            for (const char* c = text; *c; ++c) { in.typed = (uint32_t)*c; frame(1); }
            in.keyDown(13); frame(1); in.keyUp(13); frame(1);
        };
        frame(60 * 60);   // let the storm clear first
        float sunClear = length(g.frame().light.sunColor);
        type("/sunshower");
        frame(60 * 25);
        const WeatherOutputs& so = g.weather().out();
        const FrameData& F = g.frame();
        float elev = std::asin(std::clamp(normalize(F.light.trueSunDir).y, -1.0f, 1.0f)) * 57.29578f;
        std::printf("  /sunshower in game: state %s, rain %.2f, cover %.2f, sun %.2f (clear %.2f), sun elevation %.0f deg, rainbow %.2f, "
                    "glints %.2f, water sim rain %.2f\n",
                    weatherStateName(so.state), so.rain, so.coverage, length(F.light.sunColor), sunClear, elev, F.weather.rainbow,
                    F.weather.sunshower, g.sim()->waterSim().rainIntensity());
        CHECK(so.state == WeatherState::Sunshower && so.rain >= 0.45f && so.coverage <= 0.35f, "/sunshower did not work in game");
        CHECK(length(F.light.sunColor) >= 0.9f * sunClear, "the sun dims in the sunshower");
        CHECK(F.weather.sunshower > 0.8f, "no sunlit rain in the frame");
        CHECK(elev < 42.0f ? F.weather.rainbow > 0.3f : F.weather.rainbow < 0.01f, "rainbow %.2f at sun elevation %.0f", F.weather.rainbow, elev);
        CHECK(std::fabs(g.sim()->waterSim().rainIntensity() - so.rain) < 0.02f, "sunshower rain not in the water simulation");
        type("/sunshower");
        frame(60 * 30);
        CHECK(g.weather().out().state != WeatherState::Sunshower, "second /sunshower did not stop it");
    }
    std::printf("\n%s (%d failures) in %.0f s\n", g_fails ? "FAILED" : "PASSED", g_fails, nowSeconds() - t0);
    return g_fails ? 1 : 0;
}
