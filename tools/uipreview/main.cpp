// UI preview: runs the real Game headless and dumps the UI triangle lists of the main menu,
// settings (Video, Controls, Gameplay), the in-game HUD, the F3 telemetry, a storm, and the
// tutorial (its HUD and the pause menu with Skip Tutorial), so tools/uipreview/render.py can draw
// them to PNG without a GPU (layout, typography and colours exactly as the game emits them): it also writes
// the shared font atlas (atlas.r8) and the logo texture (logo.rgba) so tools/uipreview/render2.py can sample
// exactly what the renderer samples. This is a software rasterization of the UI layer only - there is no 3D
// scene behind it and it is not a GPU capture.
//   uipreview <worldDir> <outDir> [width height [dev]]     ('dev' registers dev_maps/ like archgame_dev does; run from the repo root)
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "core/Log.h"
#include "game/Game.h"
#include "miniz.h"
#include "ui/SinkLogo.h"
#include "ui/Ui.h"

using namespace ag;

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: uipreview <worldDir> <outDir>\n"); return 2; }
    logInit("uipreview.log");
    const int W = argc > 3 ? std::atoi(argv[3]) : 1280, H = argc > 4 ? std::atoi(argv[4]) : 720;
    {   // the textures every dump samples
        std::vector<uint8_t> atlas;
        buildFontAtlas(atlas);
        std::string ap = std::string(argv[2]) + "/atlas.r8";
        if (FILE* af = std::fopen(ap.c_str(), "wb")) {
            uint32_t aw = (uint32_t)kFontAtlasW, ah = (uint32_t)kFontAtlasH;
            std::fwrite(&aw, 4, 1, af);
            std::fwrite(&ah, 4, 1, af);
            std::fwrite(atlas.data(), 1, atlas.size(), af);
            std::fclose(af);
        }
        std::vector<uint8_t> rgba(kSinkLogoRawSize);
        mz_ulong n = (mz_ulong)kSinkLogoRawSize;
        if (mz_uncompress(rgba.data(), &n, kSinkLogoZlib, (mz_ulong)kSinkLogoZlibSize) == MZ_OK) {
            std::string lp = std::string(argv[2]) + "/logo.rgba";
            if (FILE* lf = std::fopen(lp.c_str(), "wb")) { std::fwrite(rgba.data(), 1, rgba.size(), lf); std::fclose(lf); }
        }
    }
    Game g;
    const bool devEdition = argc > 5 && std::string(argv[5]) == "dev";
    if (devEdition) g.setDevContentRoot("dev_maps");
    g.start(argv[1], "uipreview_settings.ini");
    g.debugHoldMenuFade(1.0f);
    Input in;
    auto frame = [&](int n) {
        for (int i = 0; i < n; ++i) {
            g.update(1.0f / 60.0f, in, W, H);
            in.beginFrame();
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
    };
    auto dump = [&](const char* name) {
        std::string p = std::string(argv[2]) + "/" + name + ".uiv";
        FILE* f = std::fopen(p.c_str(), "wb");
        if (!f) return;
        const auto& v = g.ui().vertices();
        uint32_t n = (uint32_t)v.size(), w = (uint32_t)W, h = (uint32_t)H;
        std::fwrite(&w, 4, 1, f);
        std::fwrite(&h, 4, 1, f);
        std::fwrite(&n, 4, 1, f);
        std::fwrite(v.data(), sizeof(UiVertex), n, f);
        std::fclose(f);
        if (!g.ui().logos().empty()) {
            std::string lp = std::string(argv[2]) + "/" + name + ".logos";
            if (FILE* lf = std::fopen(lp.c_str(), "w")) {
                for (const auto& q : g.ui().logos())
                    std::fprintf(lf, "%d %.2f %.2f %.2f %.2f %.5f %.5f %.5f %.5f %u %.3f\n", q.texId, q.x, q.y, q.w, q.h, q.u0, q.v0, q.u1, q.v1, q.color, q.alpha);
                std::fclose(lf);
            }
        }
        std::printf("%s: %u vertices (%zu logos)\n", name, n, g.ui().logos().size());
    };
    auto click = [&](float x, float y) { in.mouseX = x; in.mouseY = y; in.keyDown(1); frame(1); in.keyUp(1); frame(1); };
    auto key = [&](int k) { in.keyDown(k); frame(1); in.keyUp(k); frame(1); };
    double t0 = nowSeconds();
    bool dumpedLoading = false;
    for (int i = 0; g.state() == GameState::Loading && nowSeconds() - t0 < 600; ++i) {
        frame(1);
        if (!dumpedLoading && i == 6) { dump("loading"); dumpedLoading = true; }
    }
    frame(240);
    dump("menu");
    float x, y;
    if (g.menuButtonCentre("maps", x, y)) {
        click(x, y);
        frame(30);
        dump("map_select");
        if (g.menuButtonCentre("map_brief", x, y)) { click(x, y); frame(30); dump("briefing"); }
        key(27);
        frame(5);
        if (g.menuButtonCentre("brief_back", x, y)) { click(x, y); frame(5); }
        if (g.menuButtonCentre("map_back", x, y)) { click(x, y); frame(5); }
    }
    if (g.menuButtonCentre("settings", x, y)) {
        click(x, y);
        frame(5);
        dump("settings_video");
        if (g.menuButtonCentre("tab2", x, y)) { click(x, y); frame(5); dump("settings_controls"); }
        if (g.menuButtonCentre("tab1", x, y)) { click(x, y); frame(5); dump("settings_audio"); }
        if (g.menuButtonCentre("tab3", x, y)) { click(x, y); frame(5); dump("settings_gameplay"); }
        if (g.menuButtonCentre("tab6", x, y)) { click(x, y); frame(5); dump(devEdition ? "settings_sicd_dev" : "settings_destruction"); }
        if (devEdition && g.menuButtonCentre("tab5", x, y)) { click(x, y); frame(5); dump("settings_debug_dev"); }
        key(27);
        frame(5);
    }
    // hover the primary button for the hover style
    if (g.menuButtonCentre("sandbox", x, y)) { in.mouseX = x; in.mouseY = y; frame(30); dump("menu_hover"); }
    click(x, y);
    t0 = nowSeconds();
    while (g.state() != GameState::Playing && nowSeconds() - t0 < 60) frame(1);
    frame(30);
    key('2');
    frame(20);
    dump("hud");
    key(114);   // F3
    frame(10);
    dump("telemetry");
    key(114);
    key(113);   // F2
    frame(150);
    dump("hud_storm");
    key(113);
    // the tutorial: Esc to the main menu, TUTORIAL, the proving ground
    key(27);
    frame(5);
    if (g.menuButtonCentre("p_menu", x, y)) { click(x, y); frame(30); }
    if (g.menuButtonCentre("tutorial", x, y)) {
        click(x, y);
        t0 = nowSeconds();
        frame(2);
        while ((g.state() != GameState::Playing || g.tutorialStage() < 0) && nowSeconds() - t0 < 300) frame(1);
        frame(60);
        dump("tutorial_hud");
        key(27);
        frame(5);
        dump("tutorial_pause");
    }
    // Dump the 4 Windows-style OOBE screens
    g.debugSetOobeStep(0, 1.2f); frame(1); dump("oobe_0_hi");
    g.debugSetOobeStep(1, 1.2f); frame(1); dump("oobe_1_ready");
    g.debugSetOobeStep(2, 1.2f); frame(1); dump("oobe_2_keys");
    g.debugSetOobeMode(0);
    g.debugSetOobeStep(3, 1.2f); frame(1); dump("oobe_3_guide");
    in.pad.connected = true;
    g.debugSetOobeMode(1);
    g.debugSetOobeStep(2, 1.2f); frame(1); dump("oobe_2_ctrl");
    g.debugSetOobeStep(3, 1.2f); frame(1); dump("oobe_3_ctrl");
    std::printf("done\n");
    return 0;
}
