// HUD, debug overlay, main / pause / settings menus (Minecraft-style).
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

#include "game/Game.h"
#include "ui/SinkLogo.h"
#include "ui/OobeAssets.h"

namespace ag {

static std::string fmt(const char* f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

// ------------------------------------------------------------------- HUD --

// Word-wraps a line to a pixel width at a text scale (the UI font is monospaced: 8 px per char).
static std::vector<std::string> wrapText(const std::string& t, int sc, float maxW) {
    std::vector<std::string> out;
    if ((float)t.size() * 8.0f * sc <= maxW) { out.push_back(t); return out; }   // fits: keep its spacing
    size_t perLine = (size_t)std::max(8.0f, std::floor(maxW / (8.0f * sc)));
    std::string cur, word;
    auto flush = [&]() {
        while (word.size() > perLine) {   // a single word longer than the line: hard break
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
            out.push_back(word.substr(0, perLine));
            word.erase(0, perLine);
        }
        if (!cur.empty() && cur.size() + 1 + word.size() > perLine) { out.push_back(cur); cur.clear(); }
        if (!word.empty()) cur += (cur.empty() ? "" : " ") + word;
        word.clear();
    };
    for (char c : t) {
        if (c == ' ') flush();
        else word += c;
    }
    flush();
    if (!cur.empty()) out.push_back(cur);
    return out;
}

void Game::drawHud() {
    UiShadowScope shadowScope(ui_);
    if (myPlane_ >= 0 && myPlane_ < (int)planes_.size()) { drawFlightHud(); return; }
    Ui& u = ui_;
    const float s = (float)u.scale();
    const float W = (float)u.width(), H = (float)u.height();
    const int sm = std::max(1, (int)s - 1);
    const float hair = std::max(1.0f, std::floor(s * 0.5f));
    const bool drivingVehicle = portEntities_.isOccupied() || vehicles_.occupiedIndex() >= 0;
    // crosshair: four short ticks around a gap
    if (!drivingVehicle && settings_.gameplay.crosshair && state_ == GameState::Playing) {
        float cx = std::floor(W * 0.5f), cy = std::floor(H * 0.5f), g = 3 * s, l = 4 * s;
        uint32_t c = col::alpha(ident::Text, 0.85f);
        u.rect(cx - g - l, cy - hair * 0.5f, l, hair, c);
        u.rect(cx + g, cy - hair * 0.5f, l, hair, c);
        u.rect(cx - hair * 0.5f, cy - g - l, hair, l, c);
        u.rect(cx - hair * 0.5f, cy + g, hair, l, c);
    }
    // ---- tool bar (bottom centre): compact slots, the selected one marked in orange
    static const char* icons[] = {"C4", "RL", "AR", "WB", "CAR", "HM", "HS", "EX"};
    static_assert(sizeof(icons) / sizeof(icons[0]) == (size_t)Tool::Count, "icons size mismatch");
    const int n = (int)Tool::Count;
    float slot = 20 * s, gap = 2 * s, bw = slot * n + gap * (n - 1);
    float bx = std::floor((W - bw) * 0.5f), by = std::floor(H - slot - 8 * s);
    if (!drivingVehicle) {
    for (int i = 0; i < n; ++i) {
        float x = bx + i * (slot + gap);
        bool sel = (int)tool_ == i;
        u.rect(x, by, slot, slot, col::alpha(sel ? ident::Bg2 : ident::Bg0, sel ? 0.92f : 0.62f));
        u.frame(x, by, slot, slot, 1.0f, sel ? ident::Accent : col::alpha(ident::Line, 0.85f));
        if (sel) u.rect(x, by + slot - 2 * hair, slot, 2 * hair, ident::Accent);
        u.textCentered(x + slot * 0.5f, by + slot * 0.5f - 4 * sm, icons[i], sel ? ident::Text : ident::TextDim, sm);
        u.text(x + 2 * s, by + 2 * s, fmt("%d", i + 1), ident::TextMute, 1, false);
    }
    // ammo / charges on the selected slot, as a small badge
    {
        std::string badge;
        switch (tool_) {
        case Tool::Explosives: if (!charges_.empty()) badge = fmt("%d", (int)charges_.size()); break;
        case Tool::Rocket: badge = reload_ > 0 ? std::string("..") : fmt("%d", rockets_left_); break;
        case Tool::Rifle: badge = reload_ > 0 ? std::string("..") : fmt("%d", rifleMag_); break;
        case Tool::WreckingBall: badge = fmt("%d", (int)balls_.size()); break;
        default: break;
        }
        if (!badge.empty()) {
            float x = bx + (int)tool_ * (slot + gap) + slot;
            float tw = u.textWidth(badge, 1) + 3 * s;
            u.rect(x - tw, by - 5 * s, tw, 7 * s, ident::Accent);
            u.text(x - tw + 1.5f * s, by - 4.5f * s, badge, 0xFF100C0A, 1, false);
        }
    }
    // tool name + its controls, briefly, when switching (no permanent help text)
    if (toolSwitchTime_ > 0) {
        static const char* help[] = {
            "LMB place charge  /  G detonate  /  RMB size",
            "LMB fire  /  R reload",
            "LMB (hold) fire  /  R reload",
            "LMB new ball  /  swing the view  /  RMB release",
            "LMB launch a car",
            "LMB smash",
            "LMB (hold) spray  /  RMB pressure mode",
            "LMB (hold) spray CO2 / extinguish fire / push smoke",
        };
        static_assert(sizeof(help) / sizeof(help[0]) == (size_t)Tool::Count, "help size mismatch");
        float a = std::min(1.0f, toolSwitchTime_ * 1.5f);
        u.textCentered(W * 0.5f, by - 22 * s, toolName(tool_), col::alpha(ident::Text, a), (int)s);
        if (settings_.gameplay.hints) u.textCentered(W * 0.5f, by - 12 * s, help[std::clamp((int)tool_, 0, (int)Tool::Count - 1)],
                                                     col::alpha(ident::TextDim, a), sm);
    }
    }
    // ---- vitals (bottom left): a thin health line and state tags
    {
        float hw = 92 * s, hh = std::max(2.0f, 2 * hair), hx = 10 * s, hy = H - 10 * s - hh;
        float f = std::clamp(health_ / 100.0f, 0.0f, 1.0f);
        u.rect(hx, hy, hw, hh, col::alpha(ident::Bg0, 0.75f));
        uint32_t hc = health_ < 30 ? ident::Bad : (health_ < 60 ? ident::Warn : ident::Text);
        u.rect(hx, hy, hw * f, hh, hc);
        u.text(hx, hy - 10 * sm - 2 * s, fmt("%d", (int)std::ceil(std::max(0.0f, health_))), col::alpha(hc, 0.9f), sm, false);
        float tx = hx + u.textWidth("100", sm) + 4 * s;
        auto tag = [&](const char* t, uint32_t c) {
            float tw = u.textWidth(t, 1) + 4 * s;
            u.frame(tx, hy - 10 * sm - 2.5f * s, tw, 8 * s, 1.0f, c);
            u.text(tx + 2 * s, hy - 10 * sm - 1.5f * s, t, c, 1, false);
            tx += tw + 3 * s;
        };
        if (player_.flying()) tag("FLY", ident::TextDim);
        if (settings_.debug.godMode) tag("GOD", ident::Warn);
        if (slowMo_ || (autoSlowMoTimer_ > 0.0f && settings_.gameplay.autoSlowMo)) tag("SLOW 0.28x", ident::AccentHi);
    }
    // ---- quiet frame counter (top left, only when enabled)
    if (settings_.video.showFps) u.text(8 * s, 6 * s, fmt("%.0f fps  %.1f ms", fps_, frameMs_), ident::TextMute, sm, false);
    drawPhase6Hud();
    drawElevatorHud();
    drawInteractionPrompt();
    // ---- notifications: short toasts above the tool bar (bottom centre, clear of the right-hand
    // column and the top banners), newest at the bottom, fading out
    if (!hints_.empty()) {
        const float lineH = 12.0f * sm + 2 * s, maxW = std::floor(W * 0.7f);
        float ty = by - (toolSwitchTime_ > 0 ? 30 * s : 8 * s);
        for (auto it = hints_.rbegin(); it != hints_.rend(); ++it) {
            float a = std::clamp(it->second, 0.0f, 1.0f);
            std::vector<std::string> lines = wrapText(it->first, sm, maxW - 14 * s);
            float tw = 0;
            for (auto& l : lines) tw = std::max(tw, u.textWidth(l, sm));
            tw += 14 * s;
            float th = lineH * lines.size() + 4 * s;
            ty -= th;
            if (ty < H * 0.45f) break;
            float tx = std::floor((W - tw) * 0.5f);
            u.rect(tx, ty, tw, th, col::alpha(ident::Bg0, 0.82f * a));
            u.rect(tx, ty, 2 * hair, th, col::alpha(ident::Accent, a));
            for (size_t i = 0; i < lines.size(); ++i)
                u.text(tx + 8 * s, ty + 2 * s + 1 * sm + lineH * i, lines[i], col::alpha(ident::Text, a), sm, false);
            ty -= 3 * s;
        }
    }
    // ---- command console
    if (cmdOpen_) {
        float cw = std::min(W - 16 * s, 330 * s);
        float ch = 16 * s;
        float cx = 10 * s;
        float cy = by - ch - 30 * s;
        u.identPanel(cx - 2 * s, cy - 12 * s, cw + 4 * s, ch + 14 * s, 0.94f);
        u.rect(cx - 2 * s, cy - 12 * s, 2 * hair, ch + 14 * s, ident::Accent);
        u.text(cx + 3 * s, cy - 9 * s, "COMMAND   /clear  /clear water  /tsunami  /storm  /rain [light|off]  /lightning", ident::TextMute, sm, false);
        bool blink = std::fmod(time_, 0.9) < 0.5;
        std::string line = "> " + cmdInput_ + (blink ? "_" : "");
        u.text(cx + 3 * s, cy + 3 * s, line, ident::Text, (int)s, false);
    }
}

void Game::drawSpawnOverlay() {
    Ui& u = ui_;
    float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    if (spawnFade_ <= 0.001f) return;
    u.rect(0, 0, W, H, col::rgba(0, 0, 0, (int)(255 * spawnFade_)));
    if (spawnPhase_ == 0) {
        static const char* dots[] = {"", ".", "..", "..."};
        std::string t = std::string(respawning_ ? "Respawning at the airbase" : "Heading to the airbase") + dots[(int)(time_ * 3) % 4];
        u.textCentered(W * 0.5f, H * 0.5f - 4 * s, t, col::alpha(col::White, spawnFade_));
        float bw = 120 * s, bx = W * 0.5f - bw * 0.5f, by = H * 0.5f + 10 * s;
        float t01 = std::fmod((float)time_ * 0.8f, 1.0f);
        u.rect(bx, by, bw, 2 * s, col::rgba(60, 60, 60, (int)(255 * spawnFade_)));
        u.rect(bx + t01 * (bw - 20 * s), by, 20 * s, 2 * s, col::alpha(col::Green, spawnFade_));
    }
}

void Game::drawDeathScreen() {
    Ui& u = ui_;
    float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    float a = std::min(1.0f, deathTimer_ * 1.5f);
    u.rect(0, 0, W, H, col::rgba(70, 0, 0, (int)(110 * a)));
    u.textCentered(W * 0.5f, H * 0.3f, "YOU WERE DEMOLISHED", col::alpha(col::Red, a), (int)s * 3);
    u.textCentered(W * 0.5f, H * 0.3f + 34 * s, deathCause_, col::alpha(col::White, a));
    float left = std::max(0.0f, 6.0f - deathTimer_);
    if (deathTimer_ > 1.0f) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Respawn (%d)", (int)std::ceil(left));
        if (u.button("respawn", W * 0.5f - 100 * s, H * 0.55f, 200 * s, 20 * s, buf, "Back to the airbase.")) beginSpawn(true);
        if (u.button("d_menu", W * 0.5f - 100 * s, H * 0.55f + 24 * s, 200 * s, 20 * s, "Main Menu")) {
            state_ = GameState::MainMenu;
            health_ = 100;
        }
    }
    if (state_ == GameState::Dead && left <= 0) beginSpawn(true);
}

// F3: engineering telemetry and inspection. Three columns (performance and engine, weather
// and water, player and world), each a titled list of label / value rows.
void Game::drawDebugOverlay() {
    if (!sim_) return;
    Ui& u = ui_;
    const float s = (float)u.scale();
    int sm = std::max(1, u.scale() - 1);
    const float hair = std::max(1.0f, std::floor(s * 0.5f));
    const float W = (float)u.width(), H = (float)u.height();
    const Simulation& S = *sim_;
    const WorldStats& ws = sim_->voxels().stats();
    const DestructionStats& ds = sim_->destruction().stats();
    const SimStats& ss = S.stats();
    const WaterSimStats& wst = sim_->waterSim().stats();
    const VoxelFluidStats& vf = sim_->waterSim().voxelFluid().stats();
    const WeatherOutputs& wo = weather_.out();
    struct Row { std::string k, v; uint32_t c; };
    struct Section { const char* title; std::vector<Row> rows; };
    auto ms = [](float v) { return fmt("%.2f ms", v); };
    uint32_t fpsCol = fps_ >= 55 ? ident::Good : (fps_ >= 25 ? ident::Text : ident::Warn);
    Section perf{"PERFORMANCE / ENGINE", {
        {"frame", fmt("%.0f fps   %.2f ms", fps_, frameMs_), fpsCol},
        {"sim speed", fmt("%.0f %%  %s  %.1f ms x%d", ss.simSpeedPct, settings_.gameplay.simTiming == 0 ? "real-time" : "accuracy",
                          ss.lastStepDt * 1000.0f, ss.stepsThisFrame), ident::Text},
        {"render (cpu)", fmt("%.2f ms   %d draws", renderMs_, renderDraws_), ident::Text},
        {"physics / jolt", ms(ss.physicsMs), ident::Text},
        {"destruction", fmt("%.2f ms  (search %.2f)", ss.destructionMs, ds.searchMsThisFrame), ident::Text},
        {"streaming", ms(ss.streamMs), ident::Text},
        {"water sim", ms(wst.lastStepMs), ident::Text},
        {"voxel fluid", fmt("%.2f ms   %d cells", vf.lastStepMs, vf.activeCells), ident::Text},
        {"weather", ms(weatherMs_), ident::Text},
        {"interiors", fmt("%.2f ms  (max %.2f)", interiors_.stats().lastUpdateMs, interiors_.stats().maxUpdateMs), ident::Text},
        {"voxels", fmt("%.2f M  %d chunks  %d regions", ws.loadedVoxels / 1e6, ws.loadedChunks, ws.loadedRegions), ident::Text},
        {"stream queue", fmt("%d regions  %d meshes  %d edited", ws.pendingRegions, sim_->meshes().backlog(), ws.editedChunksStored), ident::Text},
        {"bodies", fmt("%d (%d active / %d)  jolt %d", ds.bodies, ds.activeBodies, settings_.budget().maxBodies, sim_->physics().totalBodies()), ident::Text},
        {"debris / particles", fmt("%d / %d   %d", ds.debris, settings_.video.debrisLimit, (int)particles_.items().size()), ident::Text},
        {"fire", fmt("%d burning voxels", ds.burning), ident::Text},
        {"jobs", fmt("detach %d  body %d  props %d", ds.pendingDetachJobs, ds.pendingBodyJobs, props_.liveColliders()), ident::Text},
        {"audio", fmt("%d voices%s", audio_->activeVoices(), audio_->backendRunning() ? "" : "  (no device)"), ident::Text},
        {"textures", texStats_.fallback
            ? std::string("OFF (textures.pak missing - flat fallback)")
            : (settings_.video.textureQuality == 0
                ? std::string("Off  (0.00 MB VRAM, ~0.0 ms)")
                : fmt("%s  %.2f MB  %s  fade %.0fm%s",
                      texStats_.tierName.c_str(), texStats_.gpuMB,
                      settings_.video.textureFilter == 0 ? "Pixel" : "Smooth",
                      (float)settings_.video.textureFadeDist,
                      (settings_.video.textureQuality == 4 && settings_.video.closeUpDetail) ? " +detail" : "")),
         texStats_.fallback ? ident::Warn : ident::Text},
    }};
    const char* compass[8] = {"E", "SE", "S", "SW", "W", "NW", "N", "NE"};
    int ci = ((int)std::lround(std::atan2(wo.windDir.y, wo.windDir.x) / (kPi / 4)) + 8) % 8;
    Section wx{"WEATHER / WATER", {
        {"state", fmt("%s%s", weatherStateName(wo.state),
                      wo.manualStorm ? ("  (" + keyOf(ACT_STORM) + ")").c_str()
                                     : (weather_.sunshowerForced() ? "  (/sunshower)" : (settings_.gameplay.dynamicWeather ? "" : "  (fixed)"))),
         ident::Text},
        {"rain", fmt("%.1f mm/h   (%.0f %%)", wo.rainMmH, wo.rain * 100.0f), ident::Text},
        {"surface wetness", fmt("%.0f %%   puddles %.0f %%", wo.wetness * 100.0f, wo.puddles * 100.0f), ident::Text},
        {"clouds / storm", fmt("%.0f %%   %.0f %%", wo.coverage * 100.0f, wo.storm * 100.0f), ident::Text},
        {"wind", fmt("%.1f m/s  from %s", wo.windSpeed, compass[(ci + 4) % 8]), ident::Text},
        {"last strike", lastStrikeDist_ >= 0 ? fmt("%.0f m   thunder %.1f s", lastStrikeDist_, lastStrikeDist_ / 343.0f) : std::string("-"),
         lastStrikeDist_ >= 0 && lastStrikeDist_ < 300 ? ident::AccentHi : ident::Text},
        {"strikes", fmt("%llu", (unsigned long long)weather_.strikeCount()), ident::Text},
        {"water cells", fmt("%d wet  %.0f m3", wst.wetCells, wst.totalVolumeM3), ident::Text},
        {"water depth max", fmt("%.2f m   %.1f m/s", wst.maxDepthM, wst.maxSpeedMs), ident::Text},
        {"tsunami", wst.macroTsunamiActive ? fmt("ACTIVE  %d cells  %.1f m", wst.macroWetCells, wst.macroMaxDepthM) : std::string("-"),
         wst.macroTsunamiActive ? ident::Warn : ident::Text},
    }};
    Vec3 fp = focusPoint();
    float ground = sim_->terrain().height(fp.x, fp.z);
    AimHit ah = aim(camPos_, camFwd_, 300.0f);
    std::string under = "-";
    if (ah.hit) {
        float dw = sim_->waterSim().depthAt(ah.point.x, ah.point.z);
        float sea = sim_->data().terrain.seaLevel;
        float seaDepth = activeMap_.hasWater ? std::max(0.0f, sea - ah.point.y) : 0.0f;
        under = fmt("%.2f m   (%.0f m away)", std::max(dw, seaDepth), ah.dist);
    }
    Section pl{"PLAYER / WORLD", {
        {"map", activeMap_.displayName.empty() ? std::string("World") : activeMap_.displayName, ident::Text},
        {"position", fmt("%.1f  %.1f  %.1f", fp.x, fp.y, fp.z), ident::Text},
        {"altitude", fmt("%.1f m above ground", fp.y - ground), ident::Text},
        {"heading", fmt("yaw %.0f   pitch %.0f", player_.yaw() / kDeg2Rad, player_.pitch() / kDeg2Rad), ident::Text},
        {"movement", myPlane_ >= 0 ? std::string("aircraft") : (vehicles_.activeVehicle() ? std::string("vehicle") : (player_.flying() ? std::string("fly mode") : std::string("on foot"))), ident::Text},
        {"water under cursor", under, ident::Text},
        {"time of day", fmt("%02d:%02d", (int)hours_, (int)((hours_ - (int)hours_) * 60.0f)), ident::Text},
        {"removed voxels", fmt("%llu   pieces %llu", (unsigned long long)ds.voxelsRemoved, (unsigned long long)ds.piecesSpawned), ident::Text},
        {"interiors", fmt("%d bldgs  %d items  %d burning", interiors_.stats().loadedBuildings, interiors_.stats().activeItems,
                          interiors_.stats().burningItems), ident::Text},
    }};
    std::vector<Section> secs = {perf, wx, pl};
    if (!disabledFx_.empty()) {
        Section d{"SHADER FALLBACKS", {}};
        for (auto& e : disabledFx_) d.rows.push_back({"off", e, ident::Warn});
        secs.push_back(d);
    }
    // one width for every panel, from the widest label + value, so nothing ever overlaps;
    // columns side by side when they fit, otherwise one under the other
    size_t needChars = 0;
    for (const Section& sec : secs)
        for (const Row& r : sec.rows) needChars = std::max(needChars, r.k.size() + r.v.size() + 3);
    // three panels side by side; else performance in one column and weather + player stacked in
    // a second; else one text size down and try again
    auto widthAt = [&](int k) { return std::floor(needChars * 8.0f * k + 12 * s); };
    int columns = 1;
    for (;;) {
        float cw = widthAt(sm);
        if (cw * 3 + 36 * s < W) { columns = 3; break; }
        if (cw * 2 + 28 * s < W) { columns = 2; break; }
        if (sm == 1) break;
        --sm;
    }
    const float colW = widthAt(sm);
    const float rowH = 12.0f * sm + 1;
    float x0 = 10 * s, y0 = std::max(10 * s, H * 0.03f);
    float x = x0, y = y0, colBottom = y0;
    for (size_t i = 0; i < secs.size(); ++i) {
        const Section& sec = secs[i];
        float h = 17 * s + rowH * sec.rows.size() + 3 * s;
        if (columns == 3 && i > 0 && i < 3) { x += colW + 8 * s; y = y0; }
        if (columns == 3 && i == 3) { x = x0; y = colBottom + 6 * s; }
        if (columns == 2 && i == 1) { x += colW + 8 * s; y = y0; }
        u.identPanel(x, y, colW, h, 0.88f);
        u.rect(x, y, colW, 2 * hair, ident::Accent);
        u.text(x + 6 * s, y + 5 * s, sec.title, ident::AccentHi, sm, false);
        float ry = y + 17 * s;
        u.rect(x + 6 * s, ry - 4 * s, colW - 12 * s, 1, col::alpha(ident::Line, 0.9f));
        for (const Row& r : sec.rows) {
            u.text(x + 6 * s, ry, r.k, ident::TextMute, sm, false);
            float vw = u.textWidth(r.v, sm);
            u.text(x + colW - vw - 6 * s, ry, r.v, r.c, sm, false);
            ry += rowH;
        }
        colBottom = std::max(colBottom, y + h);
        y += h + 6 * s;
    }
    u.text(x0, std::min(H - 12 * s, colBottom + 4 * s), "F3  hide telemetry", ident::TextMute, 1, false);
    telemetryBottom_ = colBottom + 14 * s;
}

// ------------------------------------------------------------------ menus --

void Game::drawLoading() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), un = u.unit();
    const float px = u.pxForScale(0);
    u.gradientRect(0, 0, W, H, ident::Bg1, 0xFF100D0B);
    float contentTop = H * 0.56f;
    {
        float maxLh = H * 0.22f;
        float lw = std::min(W * 0.30f, 360.0f * un);
        float lh = lw * ((float)kSinkLogoH / (float)kSinkLogoW);
        if (lh > maxLh) { lh = maxLh; lw = lh * ((float)kSinkLogoW / (float)kSinkLogoH); }
        float ly = std::floor(H * 0.20f);
        u.logo(std::floor((W - lw) * 0.5f), ly, lw, lh, 1.0f);
        u.roundRect(std::floor(W * 0.5f - 44.0f * un), std::floor(ly + lh + 10.0f * un), 88.0f * un, 3.0f * un, 1.5f * un, ident::Accent);
        contentTop = std::max(H * 0.54f, ly + lh + 36.0f * un);
    }
    if (state_ == GameState::LoadFailed) {
        u.typeCentered(W * 0.5f, contentTop, "Could not load the city.", ident::Bad, px * 1.3f, true);
        u.typeCentered(W * 0.5f, contentTop + px * 1.3f * 1.5f, "See archgame.log for details.", ident::TextDim, px * 0.9f);
        menuRects_["quit_fail"] = {W * 0.5f - 100 * un, contentTop + px * 4.4f, 200 * un, 36 * un};
        if (u.button("quit_fail", W * 0.5f - 100 * un, contentTop + px * 4.4f, 200 * un, 36 * un, "Quit")) req_.quit = true;
        return;
    }
    std::string mname = activeMap_.displayName.empty() ? "World" : activeMap_.displayName;
    u.typeCentered(W * 0.5f, contentTop, "Loading " + mname, ident::Text, px * 1.3f, true);
    const float bw = std::min(W * 0.5f, 360.0f * un), bh = 6.0f * un, bx = W * 0.5f - bw * 0.5f, by = contentTop + px * 1.3f * 1.7f;
    const float prog = u.animate(0x10ADB4Au, std::clamp(loadProgress_.load(), 0.0f, 1.0f), 1.5f);
    u.roundRect(bx, by, bw, bh, bh * 0.5f, 0x2EFFFFFF);
    if (prog > 0.002f) u.roundRect(bx, by, std::max(bh, bw * prog), bh, bh * 0.5f, ident::Accent);
    u.typeCentered(W * 0.5f, by + bh + 8.0f * un, fmt("%d%%", (int)std::lround(prog * 100.0f)), ident::TextMute, px * 0.78f);
    if (!activeMap_.tips.empty()) {
        size_t ti = (size_t)((int)(time_ / 4.5)) % activeMap_.tips.size();
        std::string tip = "Tip: " + activeMap_.tips[ti];
        const float tpx = px * 0.82f;
        while (tip.size() > 8 && u.typeWidth(tip, tpx) > W - 80.0f * un) tip.pop_back();
        const float tw = u.typeWidth(tip, tpx) + 28.0f * un, th = tpx * 1.2f + 16.0f * un, ty = by + bh + 8.0f * un + px * 0.78f * 1.6f + 14.0f * un;
        u.roundRect(W * 0.5f - tw * 0.5f, ty, tw, th, th * 0.5f, ident::FillRest);
        u.roundFrame(W * 0.5f - tw * 0.5f, ty, tw, th, th * 0.5f, std::max(1.0f, un), ident::StrokeSoft);
        u.typeCentered(W * 0.5f, ty + (th - tpx) * 0.5f - tpx * 0.1f, tip, ident::TextDim, tpx);
    }
}


// Windows 10/11-inspired Out-Of-Box Experience (OOBE): pure black canvas, crisp white typography,
// disciplined warning-orange accents. Smoothly walks first-time players through welcome ->
// preparation -> essential keybind customization -> quick controls guide -> Proving Ground.
void Game::drawOobe() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height();
    const float sc = std::clamp(H / 720.0f, 0.75f, 2.5f);
    // Deep studio obsidian background (ETS2 / AAA dark canvas)
    u.oobeRect(0, 0, W, H, 0xFF0A0908u);
    u.oobeRect(0, 0, W, std::max(2.0f, 2.5f * sc), ident::Accent);

    auto smooth01 = [](float x) {
        x = std::clamp(x, 0.0f, 1.0f);
        return x * x * (3.0f - 2.0f * x);
    };
    auto finishOobe = [&](bool launchTut) {
        campaign_.profile().oobeCompleted = true;
        campaign_.profile().save(saveRoot_ + "/profile.sav");
        saveSettings();
        if (launchTut && mapCatalog_.find("proving_ground")) {
            startTutorial();
        } else {
            if (sim_) sim_->paused = false;
            state_ = GameState::MainMenu;
        }
    };

    // Auto-detect XInput controller vs Keyboard+Mouse on first entry (user can override via top tabs)
    const bool padConnected = (in_ && in_->pad.connected);
    if (oobeInputMode_ < 0) oobeInputMode_ = padConnected ? 1 : 0;
    const int ctrlMode = oobeInputMode_;  // 0 = Keyboard & Mouse, 1 = Controller

    const bool advanceKey = in_ && (in_->pressed[13] || in_->pressed[32]);
    if (in_ && in_->pressed[27] && !u.waitingForKey()) {
        if (oobeStep_ == 3) { oobeStep_ = 2; oobeTimer_ = 0.0f; return; }
        finishOobe(oobeEnterTutorial_);
        return;
    }

    // Bottom step progress pills (4 steps)
    {
        float dotW = 24.0f * sc, dotH = 3.0f * sc, dotGap = 8.0f * sc;
        float totalW = 4 * dotW + 3 * dotGap;
        float dx = (W - totalW) * 0.5f, dy = H - 18.0f * sc;
        for (int i = 0; i < 4; ++i) {
            uint32_t dc = (i == oobeStep_) ? ident::Accent
                        : (i < oobeStep_ ? col::alpha(ident::Accent, 0.42f) : 0xFF282B34u);
            u.oobeRect(dx + i * (dotW + dotGap), dy, dotW, dotH, dc);
        }
    }

    // Top AAA studio header bar on Steps 2 & 3
    auto drawHeader = [&](const char* stepTag) {
        const float topH = 56.0f * sc;
        u.oobeRect(0, 2.5f * sc, W, topH, 0xFF0E1015u);
        u.oobeRect(0, topH + 2.5f * sc, W, 1.0f, 0xFF1E222Cu);

        float lw = 82.0f * sc;
        float lh = lw * ((float)kSinkLogoH / (float)kSinkLogoW);
        float lx = 28.0f * sc;
        float ly = 2.5f * sc + (topH - lh) * 0.5f;
        u.logo(lx, ly, lw, lh, 0.96f);
        u.oobeRect(lx + lw + 14.0f * sc, ly + 4.0f * sc, 1.0f, lh - 8.0f * sc, 0xFF2A2E3Au);
        u.oobeText(lx + lw + 26.0f * sc, 2.5f * sc + (topH - 13.0f * sc) * 0.5f, stepTag, ident::TextDim, 12.0f * sc, true);

        // Right-side device switcher: [ Keyboard & Mouse ]  [ Controller ]
        float swW = 148.0f * sc, swW2 = 112.0f * sc, swH = 28.0f * sc;
        float swY = 2.5f * sc + (topH - swH) * 0.5f;
        float swX2 = W - 28.0f * sc - swW2;
        float swX1 = swX2 - swW - 6.0f * sc;
        if (u.oobeButton("oobe_mode_kb", swX1, swY, swW, swH, "Keyboard & Mouse", ctrlMode == 0, 12.0f * sc)) {
            oobeInputMode_ = 0;
        }
        if (u.oobeButton("oobe_mode_pad", swX2, swY, swW2, swH, "Controller", ctrlMode == 1, 12.0f * sc)) {
            oobeInputMode_ = 1;
        }

        // Live auto-detected connection badge to the left of the switcher
        std::string badge = padConnected ? "Connected: XInput Controller" : "Connected: Keyboard & Mouse";
        float bpx = 11.5f * sc;
        float bw = u.oobeTextWidth(badge, bpx, false) + 26.0f * sc;
        float bx = swX1 - bw - 14.0f * sc;
        u.oobeRect(bx, swY, bw, swH, 0xFF12151Cu);
        u.oobeFrame(bx, swY, bw, swH, 1.0f, 0xFF232834u);
        u.oobeRect(bx + 10.0f * sc, swY + (swH - 6.0f * sc) * 0.5f, 6.0f * sc, 6.0f * sc,
                   padConnected ? ident::Good : ident::Accent);
        u.oobeText(bx + 21.0f * sc, swY + (swH - bpx * 1.15f) * 0.5f, badge, ident::TextDim, bpx, false);
    };

    // ---- Step 0: "Hi." (Crisp refined Inter SemiBold, smooth fade) ----
    if (oobeStep_ == 0) {
        float fadeIn = smooth01(oobeTimer_ / 0.70f);
        float fadeOut = oobeTimer_ > 2.15f ? (1.0f - smooth01((oobeTimer_ - 2.15f) / 0.55f)) : 1.0f;
        float a = fadeIn * fadeOut;
        float titlePx = 54.0f * sc;
        float yOff = (1.0f - fadeIn) * 14.0f * sc;
        u.oobeTextCentered(W * 0.5f, H * 0.41f + yOff, "Hi.", col::alpha(col::White, a), titlePx, true);
        float barW = 42.0f * sc * smooth01((oobeTimer_ - 0.30f) / 0.50f);
        u.oobeRect(W * 0.5f - barW * 0.5f, H * 0.41f + titlePx + 14.0f * sc, barW, 2.5f * sc, col::alpha(ident::Accent, a));
        u.oobeTextCentered(W * 0.5f, H - 44.0f * sc, "Click or press Enter to continue",
                           col::alpha(ident::TextMute, a * 0.85f), 12.0f * sc, false);
        if (oobeTimer_ >= 2.75f || advanceKey || (in_ && in_->pressed[1])) {
            oobeStep_ = 1;
            oobeTimer_ = 0.0f;
        }
        return;
    }

    // ---- Step 1: "We're getting everything ready for you." ----
    if (oobeStep_ == 1) {
        float fadeIn = smooth01(oobeTimer_ / 0.65f);
        float fadeOut = oobeTimer_ > 2.55f ? (1.0f - smooth01((oobeTimer_ - 2.55f) / 0.50f)) : 1.0f;
        float a = fadeIn * fadeOut;
        float yOff = (1.0f - fadeIn) * 12.0f * sc;
        u.oobeTextCentered(W * 0.5f, H * 0.40f + yOff, "We're getting everything ready for you.",
                           col::alpha(col::White, a), 28.0f * sc, true);
        u.oobeTextCentered(W * 0.5f, H * 0.40f + 42.0f * sc + yOff,
                           "Preparing SINK structural physics, PBR materials, and input profiles...",
                           col::alpha(ident::TextDim, a * 0.9f), 14.0f * sc, false);
        float bw = 260.0f * sc, bh = 3.0f * sc;
        float bx = (W - bw) * 0.5f, by = H * 0.56f;
        u.oobeRect(bx, by, bw, bh, col::alpha(0xFF222630u, a));
        float phase = std::fmod(oobeTimer_ * 0.72f, 1.0f);
        float sw = bw * 0.34f;
        float sx = bx + (bw - sw) * smooth01(phase);
        u.oobeRect(sx, by, sw, bh, col::alpha(ident::Accent, a));
        if (oobeTimer_ >= 3.10f || advanceKey || (in_ && in_->pressed[1])) {
            oobeStep_ = 2;
            oobeTimer_ = 0.0f;
        }
        return;
    }

    // Helper for orthogonal callout leader line + anchor dot + crisp Inter label
    auto drawCallout = [&](float ax, float ay, float lx, float ly, bool alignRight,
                           const std::string& keyPill, const std::string& title, const std::string& sub, bool accent) {
        uint32_t lineCol = accent ? ident::Accent : 0xFF4A5060u;
        // Anchor dot on hardware
        u.oobeRect(ax - 3.0f * sc, ay - 3.0f * sc, 6.0f * sc, 6.0f * sc, accent ? ident::AccentHi : col::White);
        // Orthogonal elbow: vertical from (ax, ay) to (ax, ly), then horizontal from (ax, ly) to (lx, ly)
        float vy0 = std::min(ay, ly), vy1 = std::max(ay, ly);
        if (vy1 - vy0 > 1.0f) u.oobeRect(ax - 0.5f, vy0, 1.5f, vy1 - vy0, lineCol);
        float hx0 = std::min(ax, lx), hx1 = std::max(ax, lx);
        if (hx1 - hx0 > 1.0f) u.oobeRect(hx0, ly - 0.5f, hx1 - hx0, 1.5f, lineCol);

        float pillPx = 11.0f * sc;
        float titlePx = 12.0f * sc;
        float subPx = 10.5f * sc;
        float pw = std::max(28.0f * sc, u.oobeTextWidth(keyPill, pillPx, true) + 12.0f * sc);
        float ph = 18.0f * sc;
        float py = ly - ph * 0.5f;
        if (alignRight) {
            float px = lx - pw - 6.0f * sc;
            u.oobeRect(px, py, pw, ph, accent ? 0xFF22140Cu : 0xFF171A22u);
            u.oobeFrame(px, py, pw, ph, 1.0f, accent ? ident::Accent : 0xFF343A48u);
            u.oobeTextCentered(px + pw * 0.5f, py + (ph - pillPx * 1.15f) * 0.5f, keyPill,
                               accent ? ident::AccentHi : col::White, pillPx, true);
            u.oobeTextRight(px - 8.0f * sc, py + 1.0f * sc, title, col::White, titlePx, true);
            if (!sub.empty()) u.oobeTextRight(px - 8.0f * sc, py + 16.0f * sc, sub, ident::TextMute, subPx, false);
        } else {
            float px = lx + 6.0f * sc;
            u.oobeRect(px, py, pw, ph, accent ? 0xFF22140Cu : 0xFF171A22u);
            u.oobeFrame(px, py, pw, ph, 1.0f, accent ? ident::Accent : 0xFF343A48u);
            u.oobeTextCentered(px + pw * 0.5f, py + (ph - pillPx * 1.15f) * 0.5f, keyPill,
                               accent ? ident::AccentHi : col::White, pillPx, true);
            u.oobeText(px + pw + 8.0f * sc, py + 1.0f * sc, title, col::White, titlePx, true);
            if (!sub.empty()) u.oobeText(px + pw + 8.0f * sc, py + 16.0f * sc, sub, ident::TextMute, subPx, false);
        }
    };

    // ---- Step 2: Customize Controls (Keyboard & Mouse OR Controller) ----
    if (oobeStep_ == 2) {
        drawHeader("FIRST-TIME SETUP  /  STEP 1 OF 2");
        float topY = 74.0f * sc;
        float footY = H - 64.0f * sc;
        float marginX = std::max(36.0f * sc, (W - 1080.0f * sc) * 0.5f);
        float contentW = W - 2.0f * marginX;

        if (ctrlMode == 0) {
            // Keyboard & Mouse Customization
            u.oobeText(marginX, topY, "Customize your controls", col::White, 24.0f * sc, true);
            u.oobeText(marginX, topY + 30.0f * sc,
                       "Click any action below to rebind it, or keep the recommended SINK defaults.",
                       ident::TextDim, 13.0f * sc, false);

            ControlSettings& c = settings_.controls;
            static const int kEssential[10] = {
                ACT_FORWARD, ACT_CONSOLE,
                ACT_BACK,    ACT_FLY,
                ACT_LEFT,    ACT_DETONATE,
                ACT_RIGHT,   ACT_ENTER_EXIT,
                ACT_JUMP,    ACT_STORM,
            };
            static const char* kLabels[10] = {
                "Move Forward",       "Command Console (Terminal)",
                "Move Backward",      "Toggle Fly Mode",
                "Strafe / Steer Left","Detonate C4 Charges",
                "Strafe / Steer Right","Enter / Exit Vehicle or Plane",
                "Jump / Fly Up",      "Toggle Thunderstorm",
            };

            float colGap = 16.0f * sc;
            float colW = (contentW - colGap) * 0.5f;
            float rowH = 38.0f * sc, rowGap = 8.0f * sc;
            float gy = topY + 62.0f * sc;
            for (int i = 0; i < 10; ++i) {
                int colIdx = i % 2, rowIdx = i / 2;
                float rx = marginX + colIdx * (colW + colGap);
                float ry = gy + rowIdx * (rowH + rowGap);
                int a = kEssential[i];
                char id[24];
                std::snprintf(id, sizeof(id), "oobe_k%d", a);
                menuRects_[id] = {rx, ry, colW, rowH};
                if (u.oobeKeyRow(id, rx, ry, colW, rowH, kLabels[i], c.bind[a], a == ACT_CONSOLE)) {
                    int clash = bindingConflict(c.bind, a);
                    if (clash >= 0) {
                        c.bind[clash] = 0;
                        oobeNotice_ = std::string(keyName(c.bind[a])) + " bound to " + kLabels[i] +
                                      " (unbound: " + std::string(actionName(clash)) + ")";
                        oobeNoticeTime_ = 5.0f;
                    }
                    onSettingsChanged(true);
                }
            }

            // Mouse sensitivity & Invert Y row right beneath the key grid
            float sy = gy + 5 * (rowH + rowGap) + 10.0f * sc;
            float sh = 46.0f * sc;
            if (u.oobeSlider("oobe_sens", marginX, sy, colW, sh, "Mouse Look Sensitivity", c.sensitivity, 1, 100, 1, "%")) {
                onSettingsChanged(true);
            }
            std::string invLbl = std::string("Invert Mouse Y-Axis:  ") + (c.invertY ? "ON" : "OFF");
            if (u.oobeButton("oobe_invy", marginX + colW + colGap, sy, colW, sh, invLbl, c.invertY != 0, 13.0f * sc)) {
                c.invertY = c.invertY ? 0 : 1;
                onSettingsChanged(true);
            }

            if (oobeNoticeTime_ > 0.0f) {
                oobeNoticeTime_ -= lastDt_ > 0 ? lastDt_ : 0.016f;
                u.oobeTextCentered(W * 0.5f, sy + sh + 12.0f * sc, oobeNotice_, ident::AccentHi, 12.5f * sc, false);
            } else {
                u.oobeTextCentered(W * 0.5f, sy + sh + 12.0f * sc,
                                   "Tip: Terminal defaults to [" + keyOf(ACT_CONSOLE) + "]. All 40+ bindings are also editable anytime in Settings > Controls.",
                                   ident::TextMute, 12.0f * sc, false);
            }
        } else {
            // Controller Setup (Driftaline-inspired studio layout in SINK palette)
            float leftW = std::min(300.0f * sc, contentW * 0.28f);
            float panelH = footY - topY - 16.0f * sc;
            u.oobeRect(marginX, topY, leftW, panelH, 0xFF101218u);
            u.oobeFrame(marginX, topY, leftW, panelH, 1.0f, 0xFF232732u);
            u.oobeRect(marginX, topY, leftW, 2.5f * sc, ident::Accent);

            float lx = marginX + 16.0f * sc, lw = leftW - 32.0f * sc;
            u.oobeText(lx, topY + 16.0f * sc, "Controller Tuning", col::White, 16.0f * sc, true);
            u.oobeText(lx, topY + 38.0f * sc, "XInput Stick & Flight Calibration", ident::TextMute, 11.5f * sc, false);

            // Visual Stick Deadzone Ring Diagram
            float ringS = 104.0f * sc;
            float rx0 = lx + (lw - ringS) * 0.5f, ry0 = topY + 64.0f * sc;
            u.oobeRect(rx0, ry0, ringS, ringS, 0xFF0A0C10u);
            u.oobeFrame(rx0, ry0, ringS, ringS, 1.0f, 0xFF2C3140u);
            u.oobeRect(rx0 + ringS * 0.5f - 0.5f, ry0 + 6.0f * sc, 1.0f, ringS - 12.0f * sc, 0xFF252A36u);
            u.oobeRect(rx0 + 6.0f * sc, ry0 + ringS * 0.5f - 0.5f, ringS - 12.0f * sc, 1.0f, 0xFF252A36u);
            float dzS = ringS * 0.24f;
            u.oobeFrame(rx0 + (ringS - dzS) * 0.5f, ry0 + (ringS - dzS) * 0.5f, dzS, dzS, 1.5f, ident::Accent);
            // Live stick position dot when controller is connected
            float sxDot = in_ ? std::clamp(in_->pad.lx, -1.0f, 1.0f) : 0.0f;
            float syDot = in_ ? std::clamp(in_->pad.ly, -1.0f, 1.0f) : 0.0f;
            float dotX = rx0 + ringS * (0.5f + sxDot * 0.42f);
            float dotY = ry0 + ringS * (0.5f - syDot * 0.42f);
            u.oobeRect(dotX - 3.5f * sc, dotY - 3.5f * sc, 7.0f * sc, 7.0f * sc, ident::AccentHi);
            u.oobeTextCentered(rx0 + ringS * 0.5f, ry0 + ringS + 8.0f * sc,
                               "Auto Deadzone: Active (15%)", ident::TextDim, 11.0f * sc, false);

            ControlSettings& c = settings_.controls;
            float cy = ry0 + ringS + 34.0f * sc;
            if (u.oobeSlider("oobe_psens", lx, cy, lw, 44.0f * sc, "Stick Sensitivity", c.sensitivity, 1, 100, 1, "%")) {
                onSettingsChanged(true);
            }
            cy += 54.0f * sc;
            std::string invLbl = std::string("Invert Pitch / Look Y:  ") + (c.invertY ? "ON" : "OFF");
            if (u.oobeButton("oobe_pinvy", lx, cy, lw, 34.0f * sc, invLbl, c.invertY != 0, 12.0f * sc)) {
                c.invertY = c.invertY ? 0 : 1;
                onSettingsChanged(true);
            }
            cy += 44.0f * sc;
            std::string flLbl = std::string("Flight Assist:  ") + (settings_.gameplay.flightControl == 0 ? "Instructor" : "Manual");
            if (u.oobeButton("oobe_pflt", lx, cy, lw, 34.0f * sc, flLbl, false, 12.0f * sc)) {
                settings_.gameplay.flightControl = settings_.gameplay.flightControl == 0 ? 1 : 0;
                onSettingsChanged(true);
            }
            if (u.oobeButton("oobe_preset", lx, topY + panelH - 44.0f * sc, lw, 32.0f * sc, "Reset to Defaults", false, 12.0f * sc)) {
                settings_.resetBindings();
                c.sensitivity = 50;
                c.invertY = 0;
                onSettingsChanged(true);
            }

            // Center-Right: 3D Matte-Black Controller Studio Render + Callout Lines
            float rightX = marginX + leftW + 24.0f * sc;
            float rightW = contentW - leftW - 24.0f * sc;
            float imgW = std::min(rightW * 0.56f, 430.0f * sc);
            float imgH = imgW * ((float)kOobeCtrlH / (float)kOobeCtrlW);
            float imgX = rightX + (rightW - imgW) * 0.36f;
            float imgY = topY + (panelH - imgH) * 0.50f;
            u.oobeImage(1, imgX, imgY, imgW, imgH, 1.0f);

            // Right-side clean orthogonal callouts
            float rLabelX = imgX + imgW + 24.0f * sc;
            drawCallout(imgX + imgW * 0.72f, imgY + imgH * 0.04f, rLabelX, imgY + imgH * 0.04f, false, "RT", "Throttle / Fire", "Accelerate or fire weapon", true);
            drawCallout(imgX + imgW * 0.76f, imgY + imgH * 0.10f, rLabelX, imgY + imgH * 0.19f, false, "RB", "Brakes / Alt Use", "Wheel brakes or charge size", false);
            drawCallout(imgX + imgW * 0.79f, imgY + imgH * 0.25f, rLabelX, imgY + imgH * 0.35f, false, "Y",  "Landing Gear", "Retract / deploy gear", false);
            drawCallout(imgX + imgW * 0.85f, imgY + imgH * 0.36f, rLabelX, imgY + imgH * 0.51f, false, "B",  "Bombs / Detonate", "Drop ordnance or blow C4", true);
            drawCallout(imgX + imgW * 0.79f, imgY + imgH * 0.47f, rLabelX, imgY + imgH * 0.67f, false, "A",  "Guns / Jump", "Aircraft guns or jump", false);
            drawCallout(imgX + imgW * 0.73f, imgY + imgH * 0.36f, rLabelX, imgY + imgH * 0.83f, false, "X",  "Flaps / Reload", "Takeoff flaps or reload", false);

            // Top-left & bottom stick callouts (vertical leaders, zero pill overlap)
            drawCallout(imgX + imgW * 0.24f, imgY + imgH * 0.06f, imgX + imgW * 0.24f, imgY - 22.0f * sc, false, "LT / LB", "Brake / Air Brake", "", false);
            drawCallout(imgX + imgW * 0.34f, imgY + imgH * 0.58f, imgX + imgW * 0.34f, imgY + imgH + 22.0f * sc, true,  "L-STICK", "Pitch, Roll & Move", "", true);
            drawCallout(imgX + imgW * 0.65f, imgY + imgH * 0.58f, imgX + imgW * 0.65f, imgY + imgH + 22.0f * sc, false, "R-STICK", "Rudder & Camera", "", false);
        }

        // Bottom Navigation Bar
        u.oobeRect(0, footY - 12.0f * sc, W, 1.0f, 0xFF1E222Cu);
        float navH = 36.0f * sc;
        menuRects_["oobe_skip"] = {marginX, footY, 120.0f * sc, navH};
        if (u.oobeButton("oobe_skip", marginX, footY, 120.0f * sc, navH, "Skip Setup", false, 13.0f * sc)) {
            finishOobe(oobeEnterTutorial_);
            return;
        }
        if (ctrlMode == 0) {
            if (u.oobeButton("oobe_reset", marginX + 132.0f * sc, footY, 136.0f * sc, navH, "Reset Defaults", false, 13.0f * sc)) {
                settings_.resetBindings();
                onSettingsChanged(true);
                oobeNotice_ = "Default SINK controls restored.";
                oobeNoticeTime_ = 4.0f;
            }
        }
        float nextW = 168.0f * sc;
        menuRects_["oobe_next"] = {W - marginX - nextW, footY, nextW, navH};
        if (u.oobeButton("oobe_next", W - marginX - nextW, footY, nextW, navH, "CONTINUE  >", true, 13.5f * sc)) {
            saveSettings();
            oobeStep_ = 3;
            oobeTimer_ = 0.0f;
            return;
        }
        return;
    }

    // ---- Step 3: AAA Visual Controls Overview (Keyboard+Mouse OR Controller) ----
    if (oobeStep_ == 3) {
        drawHeader("CONTROLS OVERVIEW  /  STEP 2 OF 2");
        float topY = 72.0f * sc;
        float footY = H - 64.0f * sc;
        float marginX = std::max(36.0f * sc, (W - 1140.0f * sc) * 0.5f);
        float contentW = W - 2.0f * marginX;

        u.oobeText(marginX, topY, ctrlMode == 0 ? "Keyboard & Mouse Overview" : "Controller Overview",
                   col::White, 22.0f * sc, true);
        u.oobeText(marginX, topY + 28.0f * sc,
                   "Your active SINK controls before entering the Proving Ground.",
                   ident::TextDim, 12.5f * sc, false);

        if (ctrlMode == 0) {
            // Centered 3D Matte-Black Keyboard & Mouse Studio Render with crisp AAA callouts
            float areaTop = topY + 56.0f * sc;
            float areaH = footY - areaTop - 16.0f * sc;
            float imgW = std::min(contentW * 0.88f, 820.0f * sc);
            float imgH = imgW * ((float)kOobeKbMouseH / (float)kOobeKbMouseW);
            float imgX = (W - imgW) * 0.5f;
            float imgY = areaTop + (areaH - imgH) * 0.50f;
            u.oobeImage(2, imgX, imgY, imgW, imgH, 1.0f);

            // Subtle glowing orange outlines on core keys on the 3D keyboard
            // (Proportional coords mapped to the 760x244 cropped TKL keyboard + mouse image)
            auto glowKey = [&](float rx, float ry, float rw, float rh) {
                u.oobeFrame(imgX + imgW * rx, imgY + imgH * ry, imgW * rw, imgH * rh, 1.8f, ident::Accent);
            };
            glowKey(0.132f, 0.388f, 0.040f, 0.114f); // W
            glowKey(0.100f, 0.525f, 0.126f, 0.113f); // A S D
            glowKey(0.066f, 0.252f, 0.299f, 0.113f); // 1 - 7
            glowKey(0.251f, 0.660f, 0.040f, 0.115f); // V
            glowKey(0.508f, 0.660f, 0.040f, 0.115f); // /

            // Top Callouts (monotonically ordered left-to-right, zero line crossings)
            float topRowY = imgY - 40.0f * sc;
            auto topCallout = [&](float ax, float ay, float lx, float elbowY, const std::string& pill, const std::string& lbl, bool acc) {
                uint32_t lc = acc ? ident::Accent : 0xFF4A5060u;
                u.oobeRect(ax - 2.5f * sc, ay - 2.5f * sc, 5.0f * sc, 5.0f * sc, acc ? ident::AccentHi : col::White);
                u.oobeRect(ax - 0.5f, elbowY, 1.5f, std::max(2.0f, ay - elbowY), lc);
                if (std::abs(lx - ax) > 2.0f) {
                    u.oobeRect(std::min(ax, lx), elbowY, std::abs(lx - ax), 1.5f, lc);
                }
                u.oobeRect(lx - 0.5f, topRowY + 18.0f * sc, 1.5f, std::max(2.0f, elbowY - (topRowY + 18.0f * sc)), lc);
                float ppx = 10.5f * sc, lpx = 11.5f * sc;
                float pw = std::max(26.0f * sc, u.oobeTextWidth(pill, ppx, true) + 10.0f * sc);
                float ph = 17.0f * sc;
                u.oobeRect(lx - pw * 0.5f, topRowY - 18.0f * sc, pw, ph, acc ? 0xFF22140Cu : 0xFF171A22u);
                u.oobeFrame(lx - pw * 0.5f, topRowY - 18.0f * sc, pw, ph, 1.0f, acc ? ident::Accent : 0xFF343A48u);
                u.oobeTextCentered(lx, topRowY - 18.0f * sc + (ph - ppx * 1.15f) * 0.5f, pill,
                                   acc ? ident::AccentHi : col::White, ppx, true);
                u.oobeTextCentered(lx, topRowY + 2.0f * sc, lbl, col::White, lpx, true);
            };

            topCallout(imgX + imgW * 0.042f, imgY + imgH * 0.135f, imgX + imgW * 0.042f, topRowY + 22.0f * sc, "Esc", "PAUSE / RESTART", false);
            topCallout(imgX + imgW * 0.172f, imgY + imgH * 0.135f, imgX + imgW * 0.195f, topRowY + 22.0f * sc, keyOf(ACT_STORM) + " / " + keyOf(ACT_DEBUG_OVERLAY), "STORM & FPS", false);
            topCallout(imgX + imgW * 0.215f, imgY + imgH * 0.308f, imgX + imgW * 0.390f, topRowY + 22.0f * sc, "1 - 7", "DEMOLITION TOOLS", true);
            topCallout(imgX + imgW * 0.250f, imgY + imgH * 0.580f, imgX + imgW * 0.625f, topRowY + 30.0f * sc, keyOf(ACT_ENTER_EXIT) + " / " + keyOf(ACT_DETONATE), "VEHICLES & DETONATE", false);
            topCallout(imgX + imgW * 0.927f, imgY + imgH * 0.255f, imgX + imgW * 0.927f, topRowY + 22.0f * sc, "LMB / RMB / Wheel", "FIRE / ALT / SWITCH", true);

            // Bottom Callouts (monotonically ordered left-to-right, zero line crossings)
            float botRowY = imgY + imgH + 36.0f * sc;
            auto botCallout = [&](float ax, float ay, float lx, float elbowY, const std::string& pill, const std::string& lbl, bool acc) {
                uint32_t lc = acc ? ident::Accent : 0xFF4A5060u;
                u.oobeRect(ax - 2.5f * sc, ay - 2.5f * sc, 5.0f * sc, 5.0f * sc, acc ? ident::AccentHi : col::White);
                u.oobeRect(ax - 0.5f, ay, 1.5f, std::max(2.0f, elbowY - ay), lc);
                if (std::abs(lx - ax) > 2.0f) {
                    u.oobeRect(std::min(ax, lx), elbowY, std::abs(lx - ax), 1.5f, lc);
                }
                u.oobeRect(lx - 0.5f, elbowY, 1.5f, std::max(2.0f, botRowY - 12.0f * sc - elbowY), lc);
                float ppx = 10.5f * sc, lpx = 11.5f * sc;
                float pw = std::max(26.0f * sc, u.oobeTextWidth(pill, ppx, true) + 10.0f * sc);
                float ph = 17.0f * sc;
                u.oobeRect(lx - pw * 0.5f, botRowY - 12.0f * sc, pw, ph, acc ? 0xFF22140Cu : 0xFF171A22u);
                u.oobeFrame(lx - pw * 0.5f, botRowY - 12.0f * sc, pw, ph, 1.0f, acc ? ident::Accent : 0xFF343A48u);
                u.oobeTextCentered(lx, botRowY - 12.0f * sc + (ph - ppx * 1.15f) * 0.5f, pill,
                                   acc ? ident::AccentHi : col::White, ppx, true);
                u.oobeTextCentered(lx, botRowY + 9.0f * sc, lbl, col::White, lpx, true);
            };

            botCallout(imgX + imgW * 0.050f, imgY + imgH * 0.790f, imgX + imgW * 0.050f, botRowY - 22.0f * sc, keyOf(ACT_SPRINT) + " / Ctrl", "SPRINT / CROUCH", false);
            botCallout(imgX + imgW * 0.163f, imgY + imgH * 0.580f, imgX + imgW * 0.210f, botRowY - 22.0f * sc, "W A S D", "MOVE & DRIVE", true);
            botCallout(imgX + imgW * 0.271f, imgY + imgH * 0.718f, imgX + imgW * 0.365f, botRowY - 26.0f * sc, keyOf(ACT_FLY), "FLY MODE", false);
            botCallout(imgX + imgW * 0.315f, imgY + imgH * 0.850f, imgX + imgW * 0.525f, botRowY - 20.0f * sc, keyOf(ACT_JUMP), "JUMP / FLY UP", false);
            botCallout(imgX + imgW * 0.528f, imgY + imgH * 0.718f, imgX + imgW * 0.700f, botRowY - 22.0f * sc, keyOf(ACT_CONSOLE), "COMMAND CONSOLE", true);
            botCallout(imgX + imgW * 0.927f, imgY + imgH * 0.650f, imgX + imgW * 0.927f, botRowY - 22.0f * sc, "Mouse", "CAMERA & AIM", false);
        } else {
            // Centered 3D Matte-Black Controller with full bilateral AAA callout diagram
            float areaTop = topY + 52.0f * sc;
            float areaH = footY - areaTop - 16.0f * sc;
            float imgW = std::min(contentW * 0.44f, 450.0f * sc);
            float imgH = imgW * ((float)kOobeCtrlH / (float)kOobeCtrlW);
            float imgX = (W - imgW) * 0.5f;
            float imgY = areaTop + (areaH - imgH) * 0.50f;
            u.oobeImage(1, imgX, imgY, imgW, imgH, 1.0f);

            float lX = imgX - 24.0f * sc;
            float rX = imgX + imgW + 24.0f * sc;
            drawCallout(imgX + imgW * 0.28f, imgY + imgH * 0.04f, lX, imgY + imgH * 0.06f, true, "LT", "Reverse / Descend", "Brake or lower throttle", false);
            drawCallout(imgX + imgW * 0.24f, imgY + imgH * 0.10f, lX, imgY + imgH * 0.28f, true, "LB", "Air Brake / Crouch", "Slow descent in flight", false);
            drawCallout(imgX + imgW * 0.22f, imgY + imgH * 0.38f, lX, imgY + imgH * 0.52f, true, "D-Pad", "Pitch Trim / Tools", "Fine-tune nose trim", false);
            drawCallout(imgX + imgW * 0.34f, imgY + imgH * 0.58f, lX, imgY + imgH * 0.78f, true, "L-Stick", "Move / Pitch & Roll", "Primary movement & flight", true);

            drawCallout(imgX + imgW * 0.72f, imgY + imgH * 0.04f, rX, imgY + imgH * 0.06f, false, "RT", "Throttle / Fire", "Full power or shoot", true);
            drawCallout(imgX + imgW * 0.76f, imgY + imgH * 0.10f, rX, imgY + imgH * 0.28f, false, "RB", "Brakes / Alt Mode", "Wheel brakes or charge size", false);
            drawCallout(imgX + imgW * 0.84f, imgY + imgH * 0.40f, rX, imgY + imgH * 0.52f, false, "A / B / X / Y", "Guns / Bombs / Flaps / Gear", "Full aircraft & demolition", true);
            drawCallout(imgX + imgW * 0.66f, imgY + imgH * 0.58f, rX, imgY + imgH * 0.78f, false, "R-Stick", "Rudder & Camera", "Look around or yaw", false);
        }

        // Bottom Navigation Bar
        u.oobeRect(0, footY - 12.0f * sc, W, 1.0f, 0xFF1E222Cu);
        float navH = 36.0f * sc;
        menuRects_["oobe_back"] = {marginX, footY, 120.0f * sc, navH};
        if (u.oobeButton("oobe_back", marginX, footY, 120.0f * sc, navH, "<  Back", false, 13.0f * sc)) {
            oobeStep_ = 2;
            oobeTimer_ = 0.0f;
            return;
        }
        float startW = 224.0f * sc;
        menuRects_["oobe_start"] = {W - marginX - startW, footY, startW, navH};
        const char* startLbl = oobeEnterTutorial_ ? "START PROVING GROUND  >" : "ENTER SINK  >";
        if (u.oobeButton("oobe_start", W - marginX - startW, footY, startW, navH, startLbl, true, 13.5f * sc)) {
            finishOobe(oobeEnterTutorial_);
            return;
        }
    }
}

// Main menu: the live cinematic showcase fills the screen. The SINK logo and a few quiet chips sit top-left,
// a row of large tiles (BeamNG-style: one wide primary tile, the rest equal) and a row of pill buttons sit
// bottom-left. Windows 11 visual language: rounded corners, soft shadows, 1 px hairlines, fast hover motion.
void Game::drawMainMenu() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), un = u.unit();
    const float px = u.pxForScale(0);
    const float fade = menuFadeDebug_ >= 0.0f ? menuFadeDebug_ : menuFade_;
    if (fade < 0.999f) u.rect(0, 0, W, H, col::rgba(0, 0, 0, (int)(255 * (1.0f - fade))));
    // legibility scrims instead of letterbox bars
    u.gradientRect(0, 0, W, H * 0.36f, 0xB4000000, 0x00000000);
    u.gradientRect(0, H * 0.38f, W, H * 0.62f, 0x00000000, 0xE0000000);
    const float mx = std::max(24.0f * un, W * 0.045f);

    // identity: the official logo, the caption, status chips
    const float logoW = std::clamp(W * 0.24f, 170.0f * un, 340.0f * un);
    const float logoH = std::floor(logoW * ((float)kSinkLogoH / (float)kSinkLogoW));
    const float ly = std::max(26.0f * un, H * 0.07f);
    u.logo(mx, ly, logoW, logoH, 1.0f);
    float cy = ly + logoH + 12.0f * un;
    u.type(mx, cy, "STRUCTURAL DEMOLITION SANDBOX", ident::TextDim, px * 0.8f, true);
    cy += px * 0.8f * 1.5f + 8.0f * un;
    auto chip = [&](float x, const char* label, bool filled) {
        const float cpx = px * 0.66f, cw = u.typeWidth(label, cpx, true) + 16.0f * un, ch = cpx * 1.15f + 8.0f * un;
        if (filled) u.roundRect(x, cy, cw, ch, ch * 0.5f, ident::Accent);
        u.roundFrame(x, cy, cw, ch, ch * 0.5f, std::max(1.0f, un), filled ? ident::Accent : col::alpha(ident::Accent, 0.85f));
        u.typeCentered(x + cw * 0.5f, cy + (ch - cpx) * 0.5f - cpx * 0.1f, label, filled ? 0xFF100C0A : ident::AccentHi, cpx, true);
        return cw + 8.0f * un;
    };
    float chx = mx;
    chx += chip(chx, "EARLY ACCESS", false);
    if (devEdition()) chx += chip(chx, "DEVELOPMENT BUILD", true);

    // tiles
    const world::MapInfo* labMap = nullptr;
    if (devEdition())
        for (const auto& mi : mapCatalog_.maps())
            if (mi.devOnly && mi.dataAvailable) { labMap = &mi; break; }
    const int nTiles = 4 + (labMap ? 1 : 0);
    const float gap = 12.0f * un, tileH = std::clamp(H * 0.19f, 96.0f * un, 150.0f * un);
    const float avail = W - 2.0f * mx;
    float unitW = std::min(196.0f * un, (avail - gap * (float)(nTiles - 1)) / ((float)nTiles + 0.35f));
    const float pillH = 30.0f * un, footH = px * 1.1f;
    const float bottom = H - std::max(22.0f * un, H * 0.04f);
    const float footY = bottom - footH;
    const float pillY = footY - 16.0f * un - pillH;
    const float tileY = pillY - 18.0f * un - tileH;
    float tx = mx;
    auto place = [&](const char* id, float w) { menuRects_[id] = {tx, tileY, w, tileH}; };
    {
        float w = unitW * 1.35f;
        place("play", w);
        if (u.tile("play", tx, tileY, w, tileH, "Play", campaign_.profile().tutorialCompleted ? "Career: contracts, XP, upgrades" : "Company career", 0, true,
                   "Company career: pick a map, complete objectives and contracts for money, XP, medals and upgrades.")) {
            campaign_.setMode(GameMode::Company);
            state_ = mapCatalog_.maps().empty() ? GameState::Spawning : GameState::MapSelect;
            if (state_ == GameState::Spawning) enterPlaying();
        }
        tx += w + gap;
    }
    {
        place("sandbox", unitW);
        std::string sbTip = "Quick-play Sandbox on " +
                            (activeMap_.hidden && !mapCatalog_.maps().empty() ? mapCatalog_.maps().front().displayName
                             : activeMap_.displayName.empty() ? std::string("the active map") : activeMap_.displayName) +
                            ": infinite budget, every tool unlocked.";
        if (u.tile("sandbox", tx, tileY, unitW, tileH, "Sandbox", "Every tool, no budget", 1, false, sbTip.c_str())) {
            campaign_.setMode(GameMode::Sandbox);
            if (activeMap_.hidden && !mapCatalog_.maps().empty()) selectMap(mapCatalog_.maps().front().id, true);   // not the proving ground
            else enterPlaying();
        }
        tx += unitW + gap;
    }
    {
        place("maps", unitW);
        if (u.tile("maps", tx, tileY, unitW, tileH, "Maps", "Choose where to demolish", 2, false,
                   "Coastal City, Desert Military Base, Oil Refinery (Sandbox or Company).")) {
            state_ = mapCatalog_.maps().empty() ? GameState::Spawning : GameState::MapSelect;
            if (state_ == GameState::Spawning) enterPlaying();
        }
        tx += unitW + gap;
    }
    {
        place("tutorial", unitW);
        if (u.tile("tutorial", tx, tileY, unitW, tileH, campaign_.profile().tutorialCompleted ? "Replay tutorial" : "Tutorial", "The proving ground", 3, false,
                   "The proving ground: movement, fly mode, every tool, a load-bearing column, the hose, weather and an arcade flight.")) {
            startTutorial();
        }
        tx += unitW + gap;
    }
    if (labMap) {
        place("lab", unitW);
        if (u.tile("lab", tx, tileY, unitW, tileH, "Destruction Lab", "Development build only", 7, false,
                   "ArchGame Structural Destruction Laboratory: material panels, structural frames, explosion rings, impact walls, "
                   "progressive-collapse frames, debris piles and a 20-storey reinforced-concrete tower.")) {
            campaign_.setMode(GameMode::Sandbox);
            selectMap(labMap->id, true);
        }
        tx += unitW + gap;
    }
    // pills
    float pxl = mx;
    auto pillAt = [&](const char* id, const char* label, float w, bool accent, const char* tip) {
        menuRects_[id] = {pxl, pillY, w, pillH};
        bool c = u.pill(id, pxl, pillY, w, pillH, label, accent, tip);
        pxl += w + 8.0f * un;
        return c;
    };
    if (pillAt("settings", "Options", 104.0f * un, false, "Video, audio, controls, gameplay and effects.")) { openSettings(false); }
    if (devEdition() && pillAt("devtools", "Dev tools", 104.0f * un, true, "Development build: debug and SICD tuning tabs of the options screen.")) {
        openSettings(false);
        settingsTab_ = 5;
    }
    if (pillAt("quit", "Exit", 88.0f * un, false, nullptr)) { saveSettings(); req_.quit = true; }

    // footer (quiet): active map and preset
    std::string mapName = activeMap_.displayName.empty() ? std::string("Coastal City") : activeMap_.displayName;
    u.type(mx, footY, mapName + "   |   " + presetName(settings_.video.preset) + " preset   |   F12 screenshot", ident::TextMute, px * 0.78f);
    // shot caption, bottom right, over the scene
    const char* shot = menuShotName();
    if (shot && *shot && fade > 0.05f) {
        float a = std::min(1.0f, fade * 1.2f);
        const float spx = px * 0.8f;
        float cw = u.typeWidth(shot, spx);
        float cx = W - cw - mx, cyy = bottom - spx * 1.2f;
        u.roundRect(cx - 12.0f * un, cyy + 1.0f * un, 3.0f * un, spx, 1.5f * un, col::alpha(ident::Accent, a));
        u.type(cx, cyy, shot, col::alpha(ident::Text, a * 0.9f), spx);
    }
}

void Game::drawMapSelect() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), un = u.unit();
    const float px = u.pxForScale(0);
    u.rect(0, 0, W, H, col::rgba(10, 9, 8, 222));
    const auto& maps = mapCatalog_.maps();
    if (selectedMapIdx_ < 0 || selectedMapIdx_ >= (int)maps.size()) selectedMapIdx_ = 0;

    const float listW = std::min(W - 48.0f * un, 640.0f * un), lx = (W - listW) * 0.5f;
    float cy = std::max(22.0f * un, H * 0.05f);
    u.type(lx, cy, "Select map", ident::Text, px * 1.5f, true);
    {
        const char* ml = campaign_.isSandbox() ? "SANDBOX" : "COMPANY";
        const float mpx = px * 0.7f, mw = u.typeWidth(ml, mpx, true) + 18.0f * un, mh = mpx * 1.15f + 9.0f * un;
        u.roundFrame(lx + listW - mw, cy + px * 0.2f, mw, mh, mh * 0.5f, std::max(1.0f, un), col::alpha(ident::Accent, 0.85f));
        u.typeCentered(lx + listW - mw * 0.5f, cy + px * 0.2f + (mh - mpx) * 0.5f - mpx * 0.1f, ml, ident::AccentHi, mpx, true);
    }
    cy += px * 1.5f * 1.35f + 14.0f * un;

    const float bottomBar = 56.0f * un, gap = 10.0f * un;
    const int n = std::max(1, (int)maps.size());
    float cardH = std::clamp((H - cy - bottomBar - 16.0f * un - gap * (float)(n - 1)) / (float)n, 66.0f * un, 104.0f * un);
    for (int i = 0; i < (int)maps.size(); ++i) {
        const auto& m = maps[i];
        const bool sel = (i == selectedMapIdx_);
        char id[24];
        std::snprintf(id, sizeof(id), "map_card%d", i);
        menuRects_[id] = {lx, cy, listW, cardH};
        if (u.cardButton(id, lx, cy, listW, cardH, sel, 10.0f * un)) selectedMapIdx_ = i;
        // thumbnail
        const float pad = 8.0f * un, thumb = cardH - 2 * pad, tx = lx + pad, ty = cy + pad;
        if (m.preview.grid > 0 && (int)m.preview.colors.size() == m.preview.grid * m.preview.grid) {
            float cell = thumb / (float)m.preview.grid;
            for (int py = 0; py < m.preview.grid; ++py)
                for (int pxx = 0; pxx < m.preview.grid; ++pxx)
                    u.rect(tx + pxx * cell, ty + py * cell, cell + 0.5f, cell + 0.5f, m.preview.colors[(size_t)py * (size_t)m.preview.grid + (size_t)pxx]);
        } else {
            u.roundRect(tx, ty, thumb, thumb, 6.0f * un, 0xFF302A25);
        }
        u.roundFrame(tx - 0.5f, ty - 0.5f, thumb + 1.0f, thumb + 1.0f, 3.0f * un, std::max(1.0f, un), ident::StrokeStrong);
        // text
        const float ix = tx + thumb + 14.0f * un, right = lx + listW - 14.0f * un;
        uint32_t diffCol = (m.difficulty == "Easy") ? ident::Good : (m.difficulty == "Hard" ? ident::Bad : ident::Warn);
        float rx = right;
        {
            const float dpx = px * 0.74f;
            float dw = u.typeWidth(m.difficulty, dpx, true) + 16.0f * un, dh = dpx * 1.15f + 8.0f * un;
            u.roundRect(rx - dw, cy + 10.0f * un, dw, dh, dh * 0.5f, col::alpha(diffCol, 0.22f));
            u.typeCentered(rx - dw * 0.5f, cy + 10.0f * un + (dh - dpx) * 0.5f - dpx * 0.1f, m.difficulty, diffCol, dpx, true);
            rx -= dw + 6.0f * un;
            if (m.devOnly) {
                const char* dv = "DEV ONLY";
                float vw = u.typeWidth(dv, dpx, true) + 16.0f * un;
                u.roundRect(rx - vw, cy + 10.0f * un, vw, dh, dh * 0.5f, ident::Accent);
                u.typeCentered(rx - vw * 0.5f, cy + 10.0f * un + (dh - dpx) * 0.5f - dpx * 0.1f, dv, 0xFF100C0A, dpx, true);
            }
        }
        {   // the name takes what the pills leave, with an ellipsis rather than running under them
            std::string nm = m.displayName;
            const float npx = px * 1.08f, maxW = rx - ix - 10.0f * un;
            if (u.typeWidth(nm, npx, true) > maxW) {
                while (nm.size() > 3 && u.typeWidth(nm + "...", npx, true) > maxW) nm.pop_back();
                nm += "...";
            }
            u.type(ix, cy + 10.0f * un, nm, ident::Text, npx, true);
        }
        double mb = m.diskSizeBytes / (1024.0 * 1024.0);
        std::string meta = fmt("%.1f km  |  %.1f MB  |  %d + %d objectives  |  Medal: %s", m.sizeMeters / 1000.0f, mb, m.primaryObjectiveCount(),
                               m.bonusObjectiveCount(), world::medalName(m.progress.bestMedal));
        u.type(ix, cy + 10.0f * un + px * 1.08f * 1.5f, meta, ident::TextDim, px * 0.78f);
        std::string desc = m.description;
        const float dpx2 = px * 0.78f, maxDescW = right - ix;
        if (u.typeWidth(desc, dpx2) > maxDescW) {
            while (!desc.empty() && u.typeWidth(desc + "...", dpx2) > maxDescW) desc.pop_back();
            size_t sp = desc.rfind(' ');
            if (sp != std::string::npos && sp > desc.size() / 2) desc.resize(sp);
            desc += "...";
        }
        u.type(ix, cy + cardH - 12.0f * un - dpx2 * 1.3f - (cardH > 88.0f * un ? dpx2 * 1.4f : 0.0f), desc, ident::TextMute, dpx2);
        if (!m.dataAvailable) u.type(ix, cy + cardH - 10.0f * un - dpx2 * 1.2f, "DATA MISSING (run tools/mapgen)", ident::Bad, dpx2, true);
        else if (m.id == activeMap_.id && cardH > 88.0f * un) u.type(ix, cy + cardH - 10.0f * un - dpx2 * 1.2f, "Loaded - instant deploy", ident::Good, dpx2, true);
        cy += cardH + gap;
    }

    const float bh = 38.0f * un, by = H - bottomBar + (bottomBar - bh) * 0.5f - 6.0f * un;
    menuRects_["map_back"] = {lx, by, 120.0f * un, bh};
    if (u.button("map_back", lx, by, 120.0f * un, bh, "Back")) state_ = GameState::MainMenu;
    menuRects_["map_mode"] = {lx + 132.0f * un, by, 180.0f * un, bh};
    if (u.button("map_mode", lx + 132.0f * un, by, 180.0f * un, bh, campaign_.isSandbox() ? "Mode: Sandbox" : "Mode: Company"))
        campaign_.setMode(campaign_.isSandbox() ? GameMode::Company : GameMode::Sandbox);
    if (!maps.empty() && maps[selectedMapIdx_].dataAvailable) {
        const float bw = 230.0f * un;
        menuRects_["map_brief"] = {lx + listW - bw, by, bw, bh};
        if (u.menuButton("map_brief", lx + listW - bw, by, bw, bh, "Briefing & Play", true)) state_ = GameState::Briefing;
    }
}

void Game::drawBriefing() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), un = u.unit();
    const float px = u.pxForScale(0);
    u.rect(0, 0, W, H, col::rgba(10, 9, 8, 230));
    const auto& maps = mapCatalog_.maps();
    if (maps.empty()) { state_ = GameState::MainMenu; return; }
    const auto& m = maps[std::clamp(selectedMapIdx_, 0, (int)maps.size() - 1)];

    const float pw = std::min(W - 48.0f * un, 640.0f * un), lx = (W - pw) * 0.5f;
    float y = std::max(22.0f * un, H * 0.05f);
    u.type(lx, y, "Mission briefing", ident::TextMute, px * 0.82f, true);
    y += px * 0.82f * 1.5f;
    u.type(lx, y, m.displayName, ident::Text, px * 1.6f, true);
    y += px * 1.6f * 1.4f + 4.0f * un;
    std::string env = fmt("%.1f km   |   %s   |   %s   |   %02d:%02d   |   Water: %s", m.sizeMeters / 1000.0f, m.difficulty.c_str(), m.weather.c_str(),
                          (int)m.timeOfDay, (int)((m.timeOfDay - (int)m.timeOfDay) * 60.0f), m.hasWater ? "yes" : "none");
    u.type(lx, y, env, ident::TextDim, px * 0.82f);
    y += px * 0.82f * 1.5f + 12.0f * un;

    const float bottomBar = 60.0f * un;
    const float panelH = std::min(H - y - bottomBar - 12.0f * un, std::max(150.0f * un, (60.0f + (float)m.objectives.size() * 38.0f) * un));
    u.card(lx, y, pw, panelH, 10.0f * un, 0.90f, true);
    float oy = y + 14.0f * un;
    u.type(lx + 16.0f * un, oy, campaign_.isSandbox() ? "Objectives (optional in Sandbox)" : "Objectives (complete the primary ones to finish)", ident::Text, px * 0.95f, true);
    oy += px * 0.95f * 1.6f + 6.0f * un;
    for (const auto& o : m.objectives) {
        if (oy + 34.0f * un > y + panelH - 30.0f * un) break;
        uint32_t tagc = o.optional ? 0xFFE6B450 : ident::AccentHi;
        std::string head = (o.optional ? "BONUS  " : "PRIMARY  ");
        u.type(lx + 16.0f * un, oy, head, tagc, px * 0.72f, true);
        float hw = u.typeWidth(head, px * 0.72f, true);
        u.type(lx + 16.0f * un + hw, oy - px * 0.04f, o.title + fmt("   $%d / %d XP", o.rewardMoney, o.rewardXp), ident::Text, px * 0.8f);
        oy += px * 0.8f * 1.45f;
        std::string desc = o.description;
        const float dpx = px * 0.72f;
        while (!desc.empty() && u.typeWidth(desc, dpx) > pw - 40.0f * un) { desc.pop_back(); if (u.typeWidth(desc + "...", dpx) <= pw - 40.0f * un) { desc += "..."; break; } }
        u.type(lx + 16.0f * un, oy, desc, ident::TextMute, dpx);
        oy += dpx * 1.5f + 8.0f * un;
    }
    u.type(lx + 16.0f * un, y + panelH - 12.0f * un - px * 0.72f,
           fmt("Gold <= %.0f s (+ bonus)   |   Silver <= %.0f s   |   Bronze: complete   |   Best: %s", m.goldSeconds, m.silverSeconds, world::medalName(m.progress.bestMedal)),
           ident::Good, px * 0.72f);

    const float bh = 38.0f * un, by = H - bottomBar + (bottomBar - bh) * 0.5f - 6.0f * un;
    menuRects_["brief_back"] = {lx, by, 160.0f * un, bh};
    if (u.button("brief_back", lx, by, 160.0f * un, bh, "Back to maps")) state_ = GameState::MapSelect;
    menuRects_["brief_deploy"] = {lx + pw - 210.0f * un, by, 210.0f * un, bh};
    if (u.menuButton("brief_deploy", lx + pw - 210.0f * un, by, 210.0f * un, bh, "Deploy", true)) selectMap(m.id, true);
}

void Game::drawPauseMenu() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), un = u.unit();
    const float px = u.pxForScale(0);
    u.rect(0, 0, W, H, ident::Scrim);
    const bool tut = tut_.active && !tut_.finished;
    const int n = 4 + (tut ? 2 : 0);
    const float bh = 36.0f * un, gap = 4.0f * un, pad = 18.0f * un;
    const float headH = px * 1.7f * 1.3f + px * 0.8f * 1.6f + 22.0f * un, footH = px * 0.7f * 1.5f + 22.0f * un;
    const float cw = std::clamp(W * 0.28f, 250.0f * un, 340.0f * un);
    const float ch = pad + headH + (float)n * (bh + gap) + footH;
    const float cx = std::floor((W - cw) * 0.5f), cyy = std::floor((H - ch) * 0.5f);
    u.card(cx, cyy, cw, ch, 12.0f * un, 0.95f, true);
    u.type(cx + pad, cyy + pad, "Paused", ident::Text, px * 1.7f, true);
    std::string sub = (activeMap_.displayName.empty() ? std::string("ArchGame") : activeMap_.displayName) + "   |   " + (campaign_.isSandbox() ? "Sandbox" : "Company");
    u.type(cx + pad, cyy + pad + px * 1.7f * 1.3f, sub, ident::TextMute, px * 0.8f);
    const float bw = cw - 2.0f * pad;
    float x = cx + pad, y = cyy + pad + headH;
    auto reg = [&](const char* id) { menuRects_[id] = {x, y, bw, bh}; };
    reg("resume");
    if (u.menuButton("resume", x, y, bw, bh, "Resume", true)) { setPaused(false); return; }
    y += bh + gap;
    reg("p_settings");
    if (u.menuButton("p_settings", x, y, bw, bh, "Options", false)) { openSettings(true); }
    y += bh + gap;
    if (tut) {
        reg("p_restartstep");
        std::string rLabel = fmt("Restart step (%d/%d)", std::clamp(tut_.stage + 1, 1, (int)TutStageCount), (int)TutStageCount);
        if (u.menuButton("p_restartstep", x, y, bw, bh, rLabel, false, "Reset and retry only the current tutorial step without restarting the whole tutorial.")) {
            restartTutorialStage();
            return;
        }
        y += bh + gap;
        reg("p_skiptut");
        if (u.menuButton("p_skiptut", x, y, bw, bh, "Skip tutorial", false, "Leave the proving ground and go straight to the maps (Main Menu > Tutorial replays it).")) {
            skipTutorial();
            return;
        }
        y += bh + gap;
    }
    reg("p_menu");
    if (u.menuButton("p_menu", x, y, bw, bh, "Main menu", false, "Return to the title screen. The city keeps its damage.")) {
        saveSettings();
        state_ = GameState::MainMenu;
        sim_->paused = false;
    }
    y += bh + gap;
    reg("p_quit");
    if (u.menuButton("p_quit", x, y, bw, bh, "Save and quit", false)) { saveSettings(); req_.quit = true; }
    u.typeCentered(cx + cw * 0.5f, cyy + ch - footH + 12.0f * un, "Esc  Resume      Up/Down  Navigate      Enter  Select", ident::TextMute, px * 0.7f);
}

void Game::openSettings(bool fromPause) {
    audio_->play2D(SND_UI_OPEN, 0.7f);
    pendingSettings_ = settings_;
    settingsOpen_ = true;
    inSettingsFromPause_ = fromPause;
}

void Game::applyPendingSettings() {
    settings_ = pendingSettings_;
    particles_.setEffects(settings_.effects);
    req_.applyVideo = true;
    saveSettings();
    settingsOpen_ = false;
}

void Game::onSettingsChanged(bool video) {
    if (video) pendingSettings_.markCustomIfDiffers();
}

void Game::drawSettings() {
    Ui& u = ui_;
    const float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale(), un = u.unit();
    const float px = u.pxForScale(0);
    u.rect(0, 0, W, H, ident::Scrim);
    float pw = std::min(W - 16 * s, 440 * s), ph = std::min(H - 16 * s, 336 * s);
    float pxl = std::floor((W - pw) * 0.5f), py = std::floor((H - ph) * 0.5f);
    u.card(pxl, py, pw, ph, 12.0f * un, 0.96f, true);
    u.type(pxl + 14 * s, py + 7 * s, "Options", ident::Text, px * 1.35f, true);
    if (devEdition()) {
        const float cpx = px * 0.62f, cw = u.typeWidth("DEVELOPMENT BUILD", cpx, true) + 14.0f * un, ch = cpx * 1.15f + 7.0f * un;
        u.roundFrame(pxl + pw - 14 * s - cw, py + 8 * s, cw, ch, ch * 0.5f, std::max(1.0f, un), col::alpha(ident::Accent, 0.85f));
        u.typeCentered(pxl + pw - 14 * s - cw * 0.5f, py + 8 * s + (ch - cpx) * 0.5f - cpx * 0.1f, "DEVELOPMENT BUILD", ident::AccentHi, cpx, true);
    }
    // The official build offers a player-facing "Destruction" page (limits and the blast-wave switch); the
    // development build adds the Debug page and the full SICD tuning page (seeds, per-material multipliers, slots).
    struct TabDef { const char* label; int page; };
    static const TabDef playerTabs[] = {{"Video", 0}, {"Audio", 1}, {"Controls", 2}, {"Gameplay", 3}, {"Effects", 4}, {"Destruction", 6}};
    static const TabDef devTabs[] = {{"Video", 0}, {"Audio", 1}, {"Controls", 2}, {"Gameplay", 3}, {"Effects", 4}, {"Debug", 5}, {"SICD", 6}};
    const TabDef* tabs = devEdition() ? devTabs : playerTabs;
    const int nTabs = devEdition() ? 7 : 6;
    if (!devEdition() && settingsTab_ == 5) settingsTab_ = 0;   // the debug page does not exist in the official build
    float tw = (pw - 28 * s) / (float)nTabs;
    for (int i = 0; i < nTabs; ++i) {
        char id[16];
        std::snprintf(id, sizeof(id), "tab%d", tabs[i].page);
        float tx = pxl + 14 * s + i * tw;
        menuRects_[id] = {tx, py + 25 * s, tw - 2 * s, 17 * s};
        if (u.tab(id, tx, py + 25 * s, tw - 2 * s, 17 * s, tabs[i].label, settingsTab_ == tabs[i].page)) settingsTab_ = tabs[i].page;
    }
    u.rect(pxl + 14 * s, py + 43 * s, pw - 28 * s, std::max(1.0f, un), ident::StrokeSoft);
    float cx = pxl + 14 * s, cy = py + 47 * s, cw = pw - 28 * s;
    switch (settingsTab_) {
    case 0: settingsVideo(cx, cy, cw); break;
    case 1: settingsAudio(cx, cy, cw); break;
    case 2: settingsControls(cx, cy, cw); break;
    case 3: settingsGameplay(cx, cy, cw); break;
    case 4: settingsEffects(cx, cy, cw); break;
    case 5: if (devEdition()) settingsDebug(cx, cy, cw); break;
    case 6: settingsSicd(cx, cy, cw); break;
    }
    if (settingsTab_ == 0 && !disabledFx_.empty()) {
        std::string l = "Unavailable (shader failed on this PC, or skipped by Dev Test Mode - see the log):";
        for (size_t i = 0; i < disabledFx_.size(); ++i) l += (i ? ", " : " ") + disabledFx_[i];
        u.type(pxl + 14 * s, py + ph - 40 * s, l, col::rgba(255, 140, 110), px * 0.7f);
    }
    const float dbw = 190 * un, dbh = 19 * s;
    menuRects_["s_done"] = {pxl + pw * 0.5f - dbw * 0.5f, py + ph - dbh - 8 * s, dbw, dbh};
    if (u.menuButton("s_done", pxl + pw * 0.5f - dbw * 0.5f, py + ph - dbh - 8 * s, dbw, dbh, "Done", true)) applyPendingSettings();
}

void Game::settingsVideo(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 14 * s, gap = 2 * s, cw = (w - 4 * s) * 0.5f;
    VideoSettings& v = pendingSettings_.video;
    float x2 = x + cw + 4 * s;
    float r = 0;
    auto row = [&]() { return y + r * (bh + gap); };
    int preset = v.preset;
    if (u.cycle("v_preset", x, row(), cw, bh, "Quality Preset", preset, {"Low", "Medium", "High", "Ultra", "Custom"},
                "Sets every quality option at once. Low is the default for weak PCs. Changing any option below switches to Custom; "
                "picking Custom keeps your current values. Changes apply when you click Done.")) {
        if (preset != (int)Preset::Custom) pendingSettings_.applyPreset((Preset)preset);
        else v.preset = (int)Preset::Custom;
    }
    if (u.sliderInt("v_res", x2, row(), cw, bh, "Resolution Scale", v.resolutionScale, 25, 100, 5,
                    "3D scene resolution in percent of the window; the HUD stays sharp. One of the biggest savings on a weak "
                    "GPU: 67% renders less than half the pixels of 100%.", "%"))
        onSettingsChanged(true);
    ++r;
    if (u.sliderInt("v_rd", x, row(), cw, bh, "Render Distance", v.renderDistance, 32, 512, 16,
                    "Radius of full-detail destructible voxels around you (metres). Biggest cost for CPU, memory and "
                    "loading: every doubling loads about four times more chunks. Beyond it buildings are drawn as LOD blocks.", "m"))
        onSettingsChanged(true);
    if (u.sliderInt("v_far", x2, row(), cw, bh, "Far Draw Distance", v.farDistance, 500, 8000, 250,
                    "How far terrain and far buildings are drawn (metres). Cheap compared to Render Distance.", "m"))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_shadow", x, row(), cw, bh, "Shadow Quality", v.shadowQuality, {"Off", "Low", "Medium", "High", "Ultra"},
                "Cascaded sun shadows. Low: 1 cascade 1024^2 up to 60 m. Medium: 2 x 1536^2, 120 m. High: 3 x 2048^2, "
                "250 m. Ultra: 4 x 2048^2, 450 m. Every cascade redraws nearby geometry, so this costs CPU and GPU."))
        onSettingsChanged(true);
    if (u.cycle("v_water", x2, row(), cw, bh, "Water Quality", v.waterQuality, {"Low", "Medium", "High", "Ultra"},
                "Ocean, always smooth (clipmap mesh, per-pixel normals, soft shore). Low: 2 FFT cascades of 64x64, "
                "0.4 m mesh near you. Medium: 3 cascades of 128, 0.3 m. High: + screen-space reflections, 0.2 m. "
                "Ultra: 3 x 256 cascades, 0.15 m mesh, finer reflections and subsurface glow."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_cloud", x, row(), cw, bh, "Cloud Quality", v.cloudQuality, {"Flat", "Low", "High", "Ultra"},
                "Flat: a painted cloud layer in the sky (cheapest). Low: volumetric clouds ray-marched at quarter "
                "resolution. High/Ultra: half resolution, more steps, detail erosion. Clouds also cast moving shadows."))
        onSettingsChanged(true);
    if (u.cycle("v_ao", x2, row(), cw, bh, "Ambient Occlusion", v.ambientOcclusion, {"Off", "SSAO", "GTAO", "GTAO Full"},
                "Screen-space ambient occlusion on top of the per-voxel AO that is always on. SSAO: half resolution, "
                "few samples. GTAO: horizon-based, half resolution. GTAO Full: full resolution, more slices."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_aa", x, row(), cw, bh, "Anti-Aliasing", v.antiAliasing, {"Off", "FXAA", "TAA"},
                "FXAA: cheap edge filter. TAA: temporal anti-aliasing (compute) - smoothest image and stable edges, "
                "costs a full-screen pass and can blur slightly in fast motion."))
        onSettingsChanged(true);
    if (u.toggle("v_bloom", x2, row(), cw, bh, "Bloom", v.bloom,
                 "Glow around explosions, the sun and bright lights (5-level downsample chain)."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_mb", x, row(), cw, bh, "Motion Blur", v.motionBlur, {"Off", "Low", "High"},
                "Camera motion blur from depth reprojection. Low: 6 samples, High: 12 samples."))
        onSettingsChanged(true);
    if (u.sliderInt("v_debris", x2, row(), cw, bh, "Debris Limit", v.debrisLimit, 50, 10000, 50,
                    "Maximum flying debris fragments (and particle budget). Each fragment costs CPU collision checks; "
                    "lower it if big explosions stutter."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_destr", x, row(), cw, bh, "Destruction Quality", v.destructionQuality, {"Low", "Medium", "High", "Ultra"},
                "Simultaneous rigid bodies (40/90/180/360), collider detail, structural-analysis time per frame, fire budget "
                "and how small loose pieces can be before they turn into debris. Main CPU cost of big collapses."))
        onSettingsChanged(true);
    if (u.toggle("v_vsync", x2, row(), cw, bh, "VSync", v.vsync,
                 "Waits for the monitor refresh: no tearing, but adds a little input latency."))
        onSettingsChanged(true);
    ++r;
    static const int fpsVals[] = {30, 60, 75, 120, 144, 240, 0};
    int fi = 6;
    for (int i = 0; i < 7; ++i)
        if (fpsVals[i] == v.fpsLimit) fi = i;
    if (u.cycle("v_fps", x, row(), cw, bh, "FPS Limit", fi, {"30", "60", "75", "120", "144", "240", "Unlimited"},
                "Caps the frame rate to save power and heat. 30 is steadier than a fluctuating 40 on weak PCs.")) {
        v.fpsLimit = fpsVals[fi];
        onSettingsChanged(true);
    }
    if (u.sliderInt("v_fov", x2, row(), cw, bh, "FOV", v.fov, 50, 110, 1, "Vertical field of view in degrees.")) onSettingsChanged(true);
    ++r;
    if (u.toggle("v_showfps", x, row(), cw, bh, "Show FPS", v.showFps, "Live frame rate and frame time in the top-left corner."))
        onSettingsChanged(true);
    if (u.toggle("v_full", x2, row(), cw, bh, "Fullscreen", v.fullscreen, ("Borderless fullscreen window (" + keyOf(ACT_FULLSCREEN) + " or Alt+Enter also toggles).").c_str()))
        onSettingsChanged(true);
    ++r;
    if (u.sliderInt("v_bright", x, row(), cw, bh, "Brightness", v.brightness, 0, 100, 5, "Exposure adjustment.", "%"))
        onSettingsChanged(true);
    if (u.cycle("v_sand", x2, row(), cw, bh, "Sand Detail", v.sandQuality, {"Low", "Medium", "High", "Ultra"},
                "Deformable sand. Low: footprints and ruts drawn in 3D within 64 m (12.5 cm mesh), micro-shadows, no "
                "ripple parallax. Medium: 96 m. High: 128 m, 6 cm mesh, parallax. Ultra: 192 m, 16-step parallax. Tracks "
                "are always saved; beyond the window they show as a coarse 40 cm relief up to 256-768 m."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_lights", x, row(), cw, bh, "Light Quality", v.lightQuality, {"Low", "Medium", "High", "Ultra"},
                "Clustered lights (street lamps, fires, aircraft lights) that each light their own pool. Low: 96 lights "
                "within 150 m. Medium: 192 / 220 m. High: 384 / 300 m, finer clusters. Ultra: 768 / 400 m."))
        onSettingsChanged(true);
    if (u.cycle("v_weatherq", x2, row(), cw, bh, "Weather Quality", v.weatherQuality, {"Low", "Medium", "High", "Ultra"},
                "Rain and wet streets. Low: light rain field, splashes near you, wet darkening, puddles with raindrop rings and "
                "sky reflections. Medium: denser rain and splashes, finer roof shelter map. High: + screen-space reflections of "
                "buildings, lamps, fires and lightning in puddles. Ultra: densest rain, longer reflections."))
        onSettingsChanged(true);
    ++r;
    if (u.cycle("v_texq", x, row(), cw, bh, "Texture Quality", v.textureQuality, {"Off", "Low", "Medium", "High", "Ultra"},
                "Material surface textures on voxels and terrain (sand & water unchanged). Off: flat voxel colours. "
                "Low: 16px albedo+roughness (0.1 MB). Medium: 32px (0.4 MB). High: 64px + normal/AO (3 MB). Ultra: 128px + close-up detail (16 MB)."))
        onSettingsChanged(true);
    if (u.cycle("v_texf", x2, row(), cw, bh, "Texture Filter", v.textureFilter, {"Pixel", "Smooth"},
                "Pixel: crisp nearest-neighbour texels (recommended on Low). Smooth: bilinear + anisotropic filtering."))
        onSettingsChanged(true);
    ++r;
    if (u.toggle("v_texdet", x, row(), cw, bh, "Close-up Detail", v.closeUpDetail,
                 "Ultra tier only: adds 4 cm micro-grain detail within 1.5 m of the camera (~4 MB VRAM)."))
        onSettingsChanged(true);
    if (u.sliderInt("v_texfade", x2, row(), cw, bh, "Texture Fade", v.textureFadeDist, 30, 300, 10,
                    "Distance (metres) where surface textures smoothly fade into clean voxel colours to prevent far shimmer.", "m"))
        onSettingsChanged(true);
    ++r;
    if (rayTracingAvail_) {
        if (u.cycle("v_rt", x, row(), cw, bh, "Ray Tracing", v.rayTracing, {"Off", "Low", "High", "Ultra"},
                    "Hardware DXR 1.1 ray-traced soft sun shadows, global illumination and reflections (DirectX 12 Ultimate)."))
            onSettingsChanged(true);
    } else {
        int locked = 0;
        u.cycle("v_rt", x, row(), cw, bh, "Ray Tracing", locked, {"Off (DX12 Required)"},
                "Hardware ray tracing requires launching in DirectX 12 Ultimate mode on a DXR 1.1 GPU.");
    }
    if (u.cycle("v_smoke", x2, row(), cw, bh, "Smoke Quality", v.smokeQuality, {"Classic", "Low", "Medium", "High"},
                "Explosion, fire and dust smoke. Classic: camera-facing puffs (cheapest). Low/Medium/High: a real 3D fluid "
                "(buoyancy, pressure, solid walls from the voxel world, so smoke fills rooms and pours out of holes you make) "
                "drawn by ray-marching. Cells are 1 m / 0.75 m / 0.5 m; Low is meant for integrated graphics."))
        onSettingsChanged(true);
}

void Game::settingsAudio(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 16 * s, gap = 3 * s;
    AudioSettings& a = pendingSettings_.audio;
    float r = 0;
    auto row = [&]() { return y + r++ * (bh + gap); };
    u.sliderInt("a_master", x, row(), w, bh, "Master Volume", a.master, 0, 100, 5, "Overall volume.", "%");
    u.sliderInt("a_fx", x, row(), w, bh, "Effects", a.effects, 0, 100, 5, "Explosions, breaking materials, weapons, impacts.", "%");
    u.sliderInt("a_amb", x, row(), w, bh, "Ambience", a.ambience, 0, 100, 5, "Wind, ocean and city background (in the game world only).", "%");
    u.sliderInt("a_music", x, row(), w, bh, "Menu Music", a.music, 0, 100, 5, "The music of the main menu.", "%");
    u.toggle("a_music_mute", x, row(), w, bh, "Mute Menu Music", a.musicMute, "Silence the menu music; interface sounds stay.");
    u.sliderInt("a_ui", x, row(), w, bh, "Interface Sounds", a.ui, 0, 100, 5, "Menu hover, click and navigation sounds.", "%");
    u.toggle("a_ui_mute", x, row(), w, bh, "Mute Interface Sounds", a.uiMute, "Silence menu hover, click and navigation sounds.");
    u.toggle("a_mute", x, row(), w, bh, "Mute When Unfocused", a.muteUnfocused, "Silence the game while another window is active.");
    if (!audio_->backendRunning()) u.text(x, row() + 4 * s, "No audio device was opened (see archgame.log).", col::Red);
}

void Game::settingsControls(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 13 * s, gap = 2 * s, cw = (w - 4 * s) * 0.5f;
    const int sm = std::max(1, u.scale() - 1);
    ControlSettings& c = pendingSettings_.controls;
    u.sliderInt("c_sens", x, y, cw, bh, "Sensitivity", c.sensitivity, 1, 100, 1, "Mouse look speed.");
    u.toggle("c_inv", x + cw + 4 * s, y, cw * 0.5f - 2 * s, bh, "Invert Y", c.invertY, "Invert vertical mouse look.");
    if (u.button("c_reset", x + cw * 1.5f + 6 * s, y, cw * 0.5f - 2 * s, bh, "Reset Keys", "Restore the default key bindings.")) {
        pendingSettings_.resetBindings();
        controlsNotice_ = "Default keys restored.";
        controlsNoticeTime_ = 4.0f;
    }
    y += bh + 5 * s;
    // category pages
    float tw = (w - 4.0f * s * (CAT_COUNT - 1)) / CAT_COUNT;
    for (int k = 0; k < CAT_COUNT; ++k) {
        char id[16];
        std::snprintf(id, sizeof(id), "c_cat%d", k);
        if (u.tab(id, x + k * (tw + 4 * s), y, tw, bh, categoryName(k), controlsPage_ == k)) controlsPage_ = k;
    }
    controlsPage_ = std::clamp(controlsPage_, 0, CAT_COUNT - 1);
    y += bh + 5 * s;
    std::vector<int> acts;
    for (int a = 0; a < ACT_COUNT; ++a)
        if (actionCategory(a) == controlsPage_) acts.push_back(a);
    int half = ((int)acts.size() + 1) / 2;
    for (int k = 0; k < (int)acts.size(); ++k) {
        int a = acts[k];
        float bx = k < half ? x : x + cw + 4 * s;
        float by = y + (k % half) * (bh + gap);
        char id[24];
        std::snprintf(id, sizeof(id), "bind%d", a);
        std::string tip = std::string("Active ") + contextLabel(actionContexts(a)) +
                          ". Click, then press a key or mouse button. Esc cancels, Delete clears the binding.";
        int before = c.bind[a];
        if (u.keyBind(id, bx, by, cw, bh, actionName(a), c.bind[a], tip.c_str()) && c.bind[a] != 0) {
            // a key does one thing wherever the action is live: the other action loses it, and says so
            int o;
            std::string moved;
            while ((o = bindingConflict(c.bind, a)) >= 0) {
                moved += (moved.empty() ? "" : ", ") + std::string(actionName(o));
                c.bind[o] = 0;
            }
            if (!moved.empty()) {
                controlsNotice_ = std::string(keyName(c.bind[a])) + " moved to " + actionName(a) + ". Now unbound: " + moved +
                                  (before ? std::string(" (") + actionName(a) + " was on " + keyName(before) + ")" : std::string()) + ".";
                controlsNoticeTime_ = 7.0f;
            }
        }
        // a clash that is still there (an edited settings.ini) is marked in orange
        if (bindingConflict(c.bind, a) >= 0) {
            u.rect(bx, by, 2 * s, bh, ident::AccentHi);
            u.rect(bx + cw - 2 * s, by, 2 * s, bh, ident::AccentHi);
        } else if (c.bind[a] == 0) {
            u.rect(bx, by, 2 * s, bh, ident::Line);
        }
    }
    float ly = y + half * (bh + gap) + 4 * s;
    int clashes = 0;
    std::string first;
    for (int a = 0; a < ACT_COUNT; ++a) {
        int o = bindingConflict(c.bind, a);
        if (o > a) {
            ++clashes;
            if (first.empty())
                first = std::string(keyName(c.bind[a])) + " is used by both " + actionName(a) + " and " + actionName(o) + " (" +
                        contextLabel(actionContexts(a) & actionContexts(o)) + ")";
        }
    }
    if (controlsNoticeTime_ > 0) {
        controlsNoticeTime_ -= lastDt_ > 0 ? lastDt_ : 0.016f;
        u.text(x, ly, controlsNotice_, ident::AccentHi, sm, false);
        ly += 12.0f * sm + 3 * s;
    }
    // the status line stays inside the panel (a smaller size, then a shorter wording)
    std::string status = clashes ? fmt("! %d key clash%s: %s", clashes, clashes > 1 ? "es" : "", first.c_str())
                                 : std::string("No key clashes. Keys may repeat only where they are never live at the same time (on foot / driving / flying).");
    int ss = sm;
    while (ss > 1 && u.textWidth(status, ss) > w) --ss;
    if (!clashes && u.textWidth(status, ss) > w) status = "No key clashes (keys repeat only across on foot / driving / flying).";
    u.text(x, ly, status, clashes ? ident::AccentHi : ident::TextMute, ss, false);
}

void Game::settingsGameplay(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 16 * s, gap = 3 * s;
    GameplaySettings& g = pendingSettings_.gameplay;
    float r = 0;
    float cw = (w - 4 * s) * 0.5f, x2 = x + cw + 4 * s;
    auto row = [&]() { return y + r++ * (bh + gap); };
    u.sliderInt("g_shake", x, row(), cw, bh, "Camera Shake", g.cameraShake, 0, 150, 5, "Screen shake from explosions and collapses.", "%");
    u.toggle("g_bob", x, row(), cw, bh, "View Bobbing", g.headBob, "Camera sway while walking.");
    u.toggle("g_cross", x, row(), cw, bh, "Crosshair", g.crosshair, "Show the aiming cross.");
    u.toggle("g_hints", x, row(), cw, bh, "Hints", g.hints, "Tool help and messages in the top-left corner.");
    u.cycle("g_size", x, row(), cw, bh, "Explosive Size", g.explosiveSize, {"Small", "Medium", "Large", "Huge"},
            "Size of the next placed charge (right click with the explosives also cycles it).");
    u.cycle("g_tod", x, row(), cw, bh, "Time of Day", g.timeOfDay, {"Noon", "Golden Hour", "Sunset", "Night"},
            ("Sun position (" + keyOf(ACT_TIME_OF_DAY) + " cycles in game). Combine with Day Cycle for a running clock.").c_str());
    u.toggle("g_fire", x, row(), cw, bh, "Fire Spread", g.fireSpread, "Fires spread to neighbouring wood, fabric and foliage.");
    u.toggle("g_cycle", x, row(), cw, bh, "Day Cycle", g.dayCycle, "Time runs: a full day and night in 24 minutes.");
    u.cycle("g_weather", x, row(), cw, bh, "Weather", g.weather, {"Clear", "Scattered Clouds", "Cloudy", "Overcast"},
            "Cloud cover of the sky in fair weather (and how much the clouds shade the ground).");
    u.toggle("g_dynwx", x, row(), cw, bh, "Dynamic Weather", g.dynamicWeather,
             "ON (default): the weather changes by itself - fair, overcast, drizzle, thunderstorms that clear again. OFF: the "
             "sky keeps the cloud cover above. F2 calls up or clears a thunderstorm either way.");
    u.cycle("g_struct", x, row(), cw, bh, "Structural Realism", g.structuralRealism, {"Off", "Low", "Medium", "High"},
            "Load-bearing collapse model. Off: connectivity only. Low (default): coarse graph, low CPU. Medium/High: finer elements, pancake & toppling.");
    u.cycle("g_simtime", x, row(), cw, bh, "Simulation Timing", g.simTiming, {"Real-time", "Accuracy"},
            "Real-time (default): keeps game speed at 100% even at 6-9 FPS using adaptive physics steps up to 1/20 s. Accuracy: fixed 1/60 s (may slow-mo on weak PCs).");
    u.cycle("g_intdet", x, row(), cw, bh, "Interior Detail", g.interiorDetail, {"Off", "Low", "Medium", "High"},
            "Lazy interior furniture around the player. Low (default): ~58 m, +/-1 floor, rugs culled first. Medium/High: wider radius and fuller rooms.");
    u.toggle("g_intwall", x, row(), cw, bh, "Interior Walls", g.interiorWalls,
             "Off (default): virtual open-plan room zones only. On: adds thin non-load-bearing plaster partition walls inside large floors.");
    // second column: sand and flight
    r = 0;
    u.toggle("g_erosion", x2, row(), cw, bh, "Sand Erosion", g.sandErosion,
             "Off (default): footprints and tyre tracks stay forever (saved in world_save/sand). On: waves wash the swash "
             "zone flat within minutes and wind slowly rounds off dry tracks.");
    u.cycle("g_realism", x2, row(), cw, bh, "Flight Realism", g.flightRealism, {"Arcade", "Realistic", "Simulator"},
            "The flight model is the same in all three. Arcade: assists coordinate turns and catch torque, stall and spin "
            "protection, idle throttle = brakes, engine starts by itself, no G effects. Realistic: protection only while "
            "mouse aim flies, G effects on (6 G tolerance, 8 G in jets). Simulator: no assists, 5 G tolerance.");
    u.cycle("g_control", x2, row(), cw, bh, "Flight Controls", g.flightControl, {"Mouse Aim", "Manual"},
            "Mouse Aim: point the camera, the instructor flies the plane there (keys still override). Manual: keyboard, "
            "gamepad (XInput) or joystick move the control surfaces directly. M switches in flight.");
    u.toggle("g_blackout", x2, row(), cw, bh, "G Blackout", g.blackout, "High G narrows and darkens your view (redout under negative G).");
    u.toggle("g_invert", x2, row(), cw, bh, "Invert Pitch", g.invertPitch, "Manual controls: pull back on the stick / mouse = nose down.");
    u.cycle("g_diff", x2, row(), cw, bh, "Difficulty", g.difficulty, {"Casual", "Standard", "Hardcore"},
            "Scales enemy bot accuracy, damage, and aggression.");
    u.toggle("g_slowmo", x2, row(), cw, bh, "Auto Slow-Mo", g.autoSlowMo,
             ("Brief cinematic slow-motion on massive blasts and ICBM impacts (" + keyOf(ACT_SLOW_MO) + " toggles manual slow-mo).").c_str());
    u.toggle("g_aim", x2, row(), cw, bh, "Aim Assist", g.aimAssist,
             "Gentle bullet magnetism against distant enemy bots.");
    u.toggle("g_hidehud", x2, row(), cw, bh, "Hide HUD", g.hideHud,
             ("Hide HUD elements for clean screenshots / video (" + keyOf(ACT_HIDE_HUD) + " toggles in game, " + keyOf(ACT_PHOTO_MODE) + " = Photo Mode).").c_str());
    // Teardown Explosion VFX moved to the Effects tab alongside Smoke/Dust/Fire/Sparks
    u.toggle("g_traffic", x2, row(), cw, bh, "Ambient Traffic (Exp)", g.ambientTraffic,
             "OFF by default. Spawns experimental moving AI traffic cars around the city.");
    u.sliderInt("g_bmrel", x2, row(), cw, bh, "BM-21 Reload", g.bm21ReloadSec, 2, 30, 1,
                "BM-21 Grad 40-tube refill duration in seconds.", "s");
    const float tutY = row();
    menuRects_["g_tutorial"] = {x2, tutY, cw, bh};
    if (u.button("g_tutorial", x2, tutY, cw, bh, "Replay Tutorial",
                 "Back to the proving ground: movement, every tool, a column collapse, the hose, weather and an arcade flight.")) {
        settingsOpen_ = false;
        startTutorial();
    }
    const float oobeY = row();
    menuRects_["g_oobe"] = {x2, oobeY, cw, bh};
    if (u.button("g_oobe", x2, oobeY, cw, bh, "Replay Setup (OOBE)",
                 "Replay the first-run welcome, essential keybind setup, and quick controls guide.")) {
        settingsOpen_ = false;
        startOobe(true);
    }
}

void Game::settingsEffects(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 16 * s, gap = 3 * s;
    EffectsSettings& e = pendingSettings_.effects;
    float cw = (w - 4 * s) * 0.5f, x2 = x + cw + 4 * s;
    float r = 0;
    auto row = [&]() { return y + r++ * (bh + gap); };
    static const std::vector<std::string> lvls = {"Off", "Low", "Normal", "High"};
    u.toggle("e_clean", x, row(), w, bh, "Clean View (No Smoke, Dust, Fire, Sparks)", e.cleanView,
             ("Master switch to see collapses clearly without smoke, dust, fire, or sparks (" + keyOf(ACT_CLEAN_VIEW) + " toggles anytime in game). Never affects physics or damage.").c_str());
    u.toggle("e_tdvfx", x, row(), w, bh, "Teardown Explosion VFX", pendingSettings_.video.teardownVfx,
             "ON (default): dense volumetric fire, dark soot smoke & dust shockwaves. OFF: lighter classic VFX.");
    u.toggle("e_lens", x, row(), w, bh, "Rain on the Lens", e.lensDrops,
             "Raindrops gather on the camera when you look up into the rain in the open, and run off. Never under a roof.");
    float rStart = r;
    u.cycle("e_smoke", x, row(), cw, bh, "Smoke", e.smoke, lvls,
            "Explosion plumes, rocket contrails and fire smoke. Off spawns zero smoke particles.");
    u.cycle("e_dust", x, row(), cw, bh, "Dust & Shockwaves", e.dust, lvls,
            "Collapse dust clouds, break dust and shockwave rings. Off spawns zero dust particles.");
    u.cycle("e_fire", x, row(), cw, bh, "Fire", e.fire, lvls,
            "Explosion fireballs, burning flames and muzzle flashes. Off spawns zero fire particles.");
    u.cycle("e_sparks", x, row(), cw, bh, "Sparks & Embers", e.sparks, lvls,
            "Metal sparks, glass glints and rising embers. Off spawns zero spark particles.");
    r = rStart;
    u.cycle("e_debris", x2, row(), cw, bh, "Debris Particles", e.debris, lvls,
            "Small cosmetic flying voxel chips. Off spawns zero debris fragments; rigid bodies and damage are unchanged.");
    u.cycle("e_lights", x2, row(), cw, bh, "Dynamic Explosion Lights", e.lights, lvls,
            "Short-lived dynamic point lights from blasts, fires and muzzles. Off spawns zero dynamic lights.");
    u.cycle("e_screen", x2, row(), cw, bh, "Screen Effects", e.screen, lvls,
            "Damage vignette and bright explosion impact flashes. Off disables both overlays.");
}


void Game::settingsSicd(float x, float y, float w) {
    Ui& u = ui_;
    const bool full = devEdition();   // seeds, save slots, mass thresholds and per-material multipliers are development tuning
    float s = (float)u.scale(), bh = 13 * s, gap = 2 * s, cw = (w - 4 * s) * 0.5f;
    SicdSettings& sc = pendingSettings_.sicd;
    float x2 = x + cw + 4 * s;
    float r = 0;
    auto row = [&]() { return y + r++ * (bh + gap); };

    if (!full) {   // player-facing destruction limits
        auto custom = [&](bool changed) { if (changed) sc.preset = 3; };
        u.toggle("sc_en", x, row(), cw, bh, "Structural collapse", sc.enabled, "Structures carry load and fall apart progressively when it is lost. Off keeps simple debris detachment only.");
        u.toggle("sc_col", x, row(), cw, bh, "Blast collateral damage", sc.collateralDamage, "The pressure wave of an explosion also shatters brittle material beyond the crater; thick walls shield what is behind them.");
        u.toggle("sc_dust", x, row(), cw, bh, "Dust unsettling", sc.dustUnsettling, "Impacts and collapses stir up dust clouds.");
        u.toggle("sc_sleep", x, row(), cw, bh, "Debris sleeping", sc.sleepControl, "Settled debris falls asleep to save CPU and wakes when a blast or a falling piece reaches it.");
        r = 0;
        custom(u.sliderInt("sc_mp", x2, row(), cw, bh, "Debris limit", sc.maxParticles, 0, 100, 1, "Most debris fragments one event may spawn (0 disables). Lower it on a weak PC.", ""));
        custom(u.sliderInt("sc_pm", x2, row(), cw, bh, "Debris multiplier", sc.particleMultiplier, 1, 50, 1, "Multiplier for the number of debris fragments.", "x"));
        custom(u.sliderInt("sc_pd", x2, row(), cw, bh, "Process distance", sc.processDistance, 15, 300, 5, "Collateral damage and collapse checks run only within this distance of you (metres).", "m"));
        u.type(x, y + 5.0f * (bh + gap), "Advanced tuning (seeds, per-material multipliers, save slots) is part of the development build.", ident::TextMute, u.pxForScale(0) * 0.72f);
        return;
    }

    u.toggle("sc_en", x, row(), cw, bh, "SICD Enabled", sc.enabled,
             "Master toggle for Structural Integrity & Collateral Damage.");
    int pr = sc.preset;
    auto slotLabel = [&](int idx) -> std::string {
        return fmt("Slot %d (%s)", idx + 1, pendingSettings_.sicdSlots[idx].maxCalculations > 0 ? "Saved" : "Empty");
    };
    if (u.cycle("sc_pre", x, row(), cw, bh, "SICD Save Slot", pr, {slotLabel(0), slotLabel(1), slotLabel(2), "Default"},
                "Select one of the 3 SICD save slots (empty by default, like original mod) or Default.")) {
        if (pr < 3) pendingSettings_.applySicdPreset(pr);
        else sc.preset = 3;
    }
    if (pr < 3 && u.button("sc_save_slot", x, row(), cw, bh, "Save Current to Slot")) {
        pendingSettings_.saveSicdSlot(pr);
    }
    auto markCustom = [&](bool changed) { if (changed) sc.preset = 3; };
    markCustom(u.sliderInt("sc_mp", x, row(), cw, bh, "Max Particles", sc.maxParticles, 0, 100, 1,
                           "Max SICD debris particles per event (0 disables).", ""));
    markCustom(u.sliderInt("sc_pm", x, row(), cw, bh, "Particle Multiplier", sc.particleMultiplier, 1, 50, 1,
                           "Multiplier for SICD debris particle count.", "x"));
    markCustom(u.sliderInt("sc_pd", x, row(), cw, bh, "Process Distance", sc.processDistance, 15, 300, 5,
                           "Max distance from player processed by SICD.", "m"));
    markCustom(u.sliderInt("sc_gs", x, row(), cw, bh, "Grounded Search Dist", sc.groundedSearchDist, 1, 10, 1,
                           "Search radius around physics events.", "m"));
    markCustom(u.sliderInt("sc_gw", x, row(), cw, bh, "Grounded Weight Red.", sc.groundedWeightReduction, 10, 1000, 10,
                           "Higher values reduce grounded weight impact.", ""));
    markCustom(u.sliderInt("sc_mb", x, row(), cw, bh, "Min Body Mass", sc.minBodyMass, 25, 2000, 25,
                           "Minimum rigid body mass processed by SICD.", "kg"));
    markCustom(u.sliderInt("sc_mc", x, row(), cw, bh, "Min Collapse Mass", sc.minCollapseMass, 50, 5000, 25,
                           "Minimum mass required to collapse structures underneath.", "kg"));
    markCustom(u.sliderInt("sc_ut", x, row(), cw, bh, "Update Time", sc.updateTimeMs, 0, 1000, 25,
                           "Batch update interval (0 = instant, 100 = 0.1s default).", "ms"));
    markCustom(u.sliderInt("sc_mx", x, row(), cw, bh, "Max Calculations", sc.maxCalculations, 200, 25000, 200,
                           "Clamp on structural checks per batch.", ""));

    r = 0;
    u.sliderInt("sc_seed", x2, row(), cw, bh, "Deterministic Seed", sc.seed, 1, 9999, 1,
                "Seed for reproducible SICD collateral damage.", "");
    u.toggle("sc_col", x2, row(), cw, bh, "Collateral Damage", sc.collateralDamage,
             "Blast pressure wave & brittle material shattering beyond primary crater.");
    u.toggle("sc_dust", x2, row(), cw, bh, "Dust Unsettling", sc.dustUnsettling,
             "Unsettle dust clouds during impacts and collapses.");
    u.toggle("sc_sleep", x2, row(), cw, bh, "Sleep Control (Exp)", sc.sleepControl,
             "Experimental sleeping debris control: settles small debris, wakes near blasts.");
    u.toggle("sc_invveh", x2, row(), cw, bh, "Invincible Vehicles", sc.invincibleVehicles,
             "Protect vehicles from SICD collateral damage.");
    u.toggle("sc_pldmg", x2, row(), cw, bh, "Player Impact Dmg [Planned]", sc.playerImpactDamage,
             "[Planned - Not Implemented] Player damage from collapsing debris.");
    u.sliderInt("sc_mcon", x2, row(), cw, bh, "Concrete Mult", sc.multConcrete, 10, 500, 10, "Damage multiplier for concrete.", "%");
    u.sliderInt("sc_mbri", x2, row(), cw, bh, "Brick Mult", sc.multBrick, 10, 500, 10, "Damage multiplier for brick.", "%");
    u.sliderInt("sc_mwoo", x2, row(), cw, bh, "Wood Mult", sc.multWood, 10, 500, 10, "Damage multiplier for wood.", "%");
    u.sliderInt("sc_mmet", x2, row(), cw, bh, "Metal Mult", sc.multMetal, 10, 500, 10, "Damage multiplier for metal.", "%");
    u.sliderInt("sc_mgla", x2, row(), cw, bh, "Glass/Plaster Mult", sc.multGlass, 10, 500, 10, "Damage multiplier for glass.", "%");
}

void Game::settingsDebug(float x, float y, float w) {
    Ui& u = ui_;
    float s = (float)u.scale(), bh = 16 * s, gap = 3 * s;
    DebugSettings& d = pendingSettings_.debug;
    float r = 0;
    auto row = [&]() { return y + r++ * (bh + gap); };
    u.toggle("d_ov", x, row(), w, bh, "Debug Overlay", d.overlay,
             "Voxel counts, chunk rebuilds, rigid bodies, frame-time breakdown (F3 toggles in game).");
    u.toggle("d_wire", x, row(), w, bh, "Wireframe", d.wireframe, "Draw world geometry as wireframe.");
    u.toggle("d_col", x, row(), w, bh, "Show Colliders", d.showColliders, "Draw the box colliders of dynamic pieces.");
    u.toggle("d_chunks", x, row(), w, bh, "Show Chunk Bounds", d.showChunkBounds, "Outline loaded 8 m voxel chunks near you.");
    u.toggle("d_freeze", x, row(), w, bh, "Freeze Physics", d.freezePhysics, "Pause rigid bodies and debris (tools still carve).");
    u.toggle("d_god", x, row(), w, bh, "God Mode", d.godMode, "Explosions do not knock you around.");
    u.toggle("d_wheels", x, row(), w, bh, "Show Wheel Axes", d.showWheelAxes,
             "Draw vehicle wheel positions, radii, front/rear classification, and forward axis.");
    u.toggle("d_struct", x, row(), w, bh, "Structure View", d.structureView,
             ("Color structural elements green-to-red by load utilization, show graph edges & stats (" + keyOf(ACT_STRUCTURE_VIEW) + " toggles in game).").c_str());
}


// Everything mission-related, laid out on two stacks that never overlap: a right-hand column
// (mode, demolition count, combo, objectives, contract) and a top-centre column (alarm, objective
// banner, radio, ICBM telemetry); notifications start under the latter.
void Game::drawPhase6Hud() {
    Ui& u = ui_;
    float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    int sm = std::max(1, (int)s - 1);
    const float hair = std::max(1.0f, std::floor(s * 0.5f));
    const float colW = std::min(W * 0.32f, 196 * s);
    const float rx = W - 10 * s;            // right edge of the right column
    float ry = 8 * s;
    // F3 telemetry takes the top of the screen: the right-hand column steps aside
    const bool telemetry = overlay_ || settings_.debug.overlay;
    const bool rightColumn = !telemetry;
    // mode
    if (rightColumn) {
        std::string mode = campaign_.isSandbox() ? std::string("SANDBOX")
                                                 : fmt("COMPANY   $%d   RANK %d", campaign_.profile().money, campaign_.profile().rank);
        u.text(rx - u.textWidth(mode, sm), ry, mode, ident::TextMute, sm, false);
        ry += 11 * s;
    }
    // demolition counter with a short orange pop when it grows
    if (rightColumn) {
        if (demolishedTons_ > demolishedShown_ + 0.05f) demolishPop_ = 1.0f;
        demolishedShown_ += (demolishedTons_ - demolishedShown_) * 0.15f;
        demolishPop_ *= 0.9f;
        std::string v = fmt("%.1f t", demolishedShown_);
        u.text(rx - u.textWidth("DEMOLISHED", sm), ry, "DEMOLISHED", ident::TextMute, sm, false);
        ry += 4 * s + 9.0f * sm;
        u.text(rx - u.textWidth(v, (int)s), ry, v, demolishPop_ > 0.3f ? ident::AccentHi : ident::Text, (int)s, false);
        ry += 16 * s;
    }
    if (rightColumn && campaign_.comboTimer() > 0.0f && campaign_.comboMult() > 1.05f) {
        std::string cb = fmt("CHAIN x%.1f  (%d)", campaign_.comboMult(), campaign_.comboCount());
        float tw = u.textWidth(cb, sm) + 8 * s;
        u.rect(rx - tw, ry, tw, 11 * s, col::alpha(ident::Accent, 0.9f));
        u.text(rx - tw + 4 * s, ry + 2 * s, cb, 0xFF100C0A, sm, false);
        ry += 15 * s;
    }
    // objectives (J folds the panel to its header)
    const float rightTop = ry;
    if (rightColumn && objectives_.hasObjectives()) {
        float ox = rx - colW;
        bool folded = settings_.gameplay.objectivesCollapsed != 0;
        int ti = objectives_.trackedIndex();
        bool alarm = objectives_.alarmActive();
        float oh = folded ? 13 * s : (ti >= 0 ? 44.0f : 28.0f) * s;
        u.identPanel(ox, ry, colW, oh, 0.8f);
        u.rect(ox, ry, 2 * hair, oh, alarm ? ident::Bad : ident::Accent);
        std::string head = fmt("OBJECTIVES  %d/%d", objectives_.primaryCompleted(), objectives_.primaryTotal());
        if (objectives_.bonusTotal() > 0) head += fmt("   BONUS %d/%d", objectives_.bonusCompleted(), objectives_.bonusTotal());
        u.text(ox + 6 * s, ry + 3 * s, head, ident::Text, sm, false);
        std::string clock = fmt("%02d:%02d", (int)(objectives_.elapsedSeconds() / 60.0f), (int)objectives_.elapsedSeconds() % 60);
        u.text(ox + colW - u.textWidth(clock, sm) - 5 * s, ry + 3 * s, clock, ident::TextMute, sm, false);
        if (!folded) {
            if (ti >= 0) {
                const auto& o = objectives_.objectives()[ti];
                std::string prog;
                float frac = -1;
                if (o.def.type == world::ObjectiveType::DestroyTarget || o.def.type == world::ObjectiveType::DestroyTonnage) {
                    prog = fmt("%.0f / %.0f t", o.progressTons, o.def.targetTons);
                    frac = o.def.targetTons > 0 ? o.progressTons / o.def.targetTons : 0;
                } else if (o.def.type == world::ObjectiveType::ClearEnemies) {
                    prog = fmt("%d / %d hostiles", o.progressCount, o.scaledTargetCount);
                    frac = o.scaledTargetCount > 0 ? (float)o.progressCount / o.scaledTargetCount : 0;
                } else if (o.def.type == world::ObjectiveType::StealExtract) {
                    prog = o.itemCarried ? "CARRYING - REACH THE EXIT" : "Infiltrate and grab the item";
                } else if (o.def.type == world::ObjectiveType::SurviveTimer) {
                    prog = fmt("%.0f / %.0f s", o.progressTime, o.def.timerSeconds);
                    frac = o.def.timerSeconds > 0 ? o.progressTime / o.def.timerSeconds : 0;
                } else {
                    prog = "In progress";
                }
                u.text(ox + 6 * s, ry + 14 * s, o.def.title, ident::TextDim, sm, false);
                u.text(ox + 6 * s, ry + 25 * s, prog, o.itemCarried ? ident::Bad : ident::Text, sm, false);
                if (frac >= 0) {
                    float pw = colW - 12 * s;
                    u.rect(ox + 6 * s, ry + 36 * s, pw, hair * 2, col::alpha(ident::Line, 0.9f));
                    u.rect(ox + 6 * s, ry + 36 * s, pw * std::clamp(frac, 0.0f, 1.0f), hair * 2, ident::Accent);
                }
            } else if (objectives_.missionComplete()) {
                u.text(ox + 6 * s, ry + 15 * s, std::string("COMPLETE - ") + world::medalName(objectives_.earnedMedal()) + " MEDAL", ident::Good, sm, false);
            }
        }
        ry += oh + 5 * s;
    }
    if (rightColumn && campaign_.hasActive()) {
        const Contract& c = campaign_.active();
        float bh = 38 * s, bx = rx - colW;
        u.identPanel(bx, ry, colW, bh, 0.8f);
        u.rect(bx, ry, 2 * hair, bh, ident::Warn);
        u.text(bx + 6 * s, ry + 3 * s, fmt("CONTRACT  %s  T%d", c.title.c_str(), c.tier), ident::Text, sm, false);
        std::string prog;
        if (c.targetTons > 0.0f) prog += fmt("Tons %.0f/%.0f  ", campaign_.activeTons(), c.targetTons);
        if (c.enemyCount > 0) prog += fmt("Bots %d/%d  ", campaign_.activeKills(), c.enemyCount);
        if (c.hostageCount > 0) prog += fmt("Hostages %d/%d  ", campaign_.activeHostagesRescued(), c.hostageCount);
        if (c.convoyCount > 0) prog += fmt("Convoy %d/%d  ", campaign_.activeConvoyDestroyed(), c.convoyCount);
        u.text(bx + 6 * s, ry + 14 * s, prog, ident::TextDim, sm, false);
        u.text(bx + 6 * s, ry + 25 * s, fmt("Time %.0fs / par %.0fs   +$%d", campaign_.activeTime(), c.parTime, c.baseReward), ident::TextMute, sm, false);
        ry += bh + 5 * s;
    }
    // ---- top centre: banners stacked; they never run under the right-hand column (smaller type
    // and wrapping instead) and sit below the F3 panels when those are open
    float cy = telemetry ? std::max(8 * s, telemetryBottom_ + 6 * s) : 8 * s;
    const bool columnUsed = rightColumn && ry > rightTop + 1.0f;
    const float bandW = columnUsed ? 2.0f * ((rx - colW) - W * 0.5f) - 12 * s : W * 0.8f;
    auto banner = [&](const std::string& t, uint32_t bg, uint32_t fg, int sc) {
        while (sc > 1 && u.textWidth(t, sc) + 18 * s > bandW) --sc;
        std::vector<std::string> lines = wrapText(t, sc, bandW - 18 * s);
        float tw = 0;
        for (auto& l : lines) tw = std::max(tw, u.textWidth(l, sc));
        float lineH = 12.0f * sc + 1;
        float bw = tw + 18 * s, bh = lineH * lines.size() + 6 * s;
        u.rect(W * 0.5f - bw * 0.5f, cy, bw, bh, bg);
        for (size_t i = 0; i < lines.size(); ++i) u.textCentered(W * 0.5f, cy + 3 * s + 2.0f * sc + lineH * i, lines[i], fg, sc);
        cy += bh + 4 * s;
    };
    if (objectives_.hasObjectives() && objectives_.alarmActive()) {
        bool flashOn = ((int)(time_ * 4.0) & 1) == 0;
        banner(fmt("ALARM  -  ESCAPE TO THE EXIT  %.1f s", objectives_.alarmRemaining()),
               flashOn ? col::alpha(ident::Bad, 0.92f) : col::rgba(90, 16, 16, 210), ident::Text, (int)s);
    } else if (objBannerTimer_ > 0.0f && !objBannerText_.empty()) {
        banner(objBannerText_, col::alpha(ident::Bg0, 0.88f), ident::AccentHi, (int)s);
    }
    if (campaign_.radioTimer() > 0.0f && !campaign_.radioLine().empty()) {
        float a = std::min(1.0f, campaign_.radioTimer());
        banner(campaign_.radioLine(), col::alpha(ident::Bg0, 0.8f * a), col::alpha(ident::Text, a), sm);
    }
    const IcbmSilo& ic = vehicles_.icbm();
    if (ic.phase > 0) banner(fmt("ICBM  %s   ALT %.0f m   %.0f km/h", ic.status.c_str(), ic.altM, ic.speedKmh), col::rgba(90, 22, 12, 210), ident::Text, sm);
    // ---- world markers for active objectives
    if (objectives_.hasObjectives()) {
        for (const auto& o : objectives_.objectives()) {
            if (o.state != ObjState::Active) continue;
            bool exitM = o.def.type == world::ObjectiveType::StealExtract && o.itemCarried;
            Vec3 wp = exitM ? o.def.exitPos : o.def.targetPos;
            float sx, sy;
            if (!projectToScreen(wp + Vec3(0, 4.0f, 0), sx, sy)) continue;
            float dist = length(wp - focusPoint());
            const char* tag = exitM ? "EXIT" : (o.def.optional ? "BONUS" : "OBJ");
            uint32_t mc = exitM ? ident::Good : (o.def.optional ? ident::TextDim : ident::Accent);
            float d = 3 * s;
            u.rect(sx - d, sy - hair, 2 * d, 2 * hair, mc);
            u.rect(sx - hair, sy - d, 2 * hair, 2 * d, mc);
            u.textCentered(sx, sy - 12 * s, fmt("%s  %.0f m", tag, dist), mc, sm);
        }
    }
    // ---- driving panel (bottom left, above the vitals)
    if (const Vehicle* v = vehicles_.activeVehicle()) {
        bool isBm = (v->kind == VehicleKind::BM21Grad);
        float vw = isBm ? 236 * s : 176 * s;
        float vh = isBm ? 64 * s : 40 * s;
        float vx = 10 * s, vy = H - vh - 30 * s;
        u.identPanel(vx, vy, vw, vh, 0.85f);
        u.rect(vx, vy, 2 * hair, vh, ident::Accent);
        u.text(vx + 6 * s, vy + 4 * s, VehicleSystem::kindName(v->kind), ident::Text, sm, false);
        u.text(vx + 6 * s, vy + 15 * s, fmt("%.0f km/h   HP %.0f%%", std::fabs(v->speed) * 3.6f, 100.0f * v->hp / std::max(1.0f, v->maxHp)),
               ident::TextDim, sm, false);
        if (isBm) {
            std::string rs = v->reloadTimer > 0.0f ? fmt("RELOADING %.1f s  (%d/40)", v->reloadTimer, v->rocketsLeft)
                                                   : fmt("TUBES %d/40   MODE %s", v->rocketsLeft, VehicleSystem::fireModeName(v->fireMode));
            u.text(vx + 6 * s, vy + 26 * s, rs, ident::AccentHi, sm, false);
            const TrajectoryPreview& tp = vehicles_.lastPreview();
            float elDeg = v->turretPitch * 57.29578f;
            float azDeg = std::fmod(v->turretYaw * 57.29578f + 360.0f, 360.0f);
            u.text(vx + 6 * s, vy + 37 * s, fmt("RNG %.0f m   TOF %.1f s   +/-%.0f m   EL %.0f   AZ %.0f%s", tp.rangeM, tp.flightTimeS,
                                                tp.dispersionM, elDeg, azDeg, tp.inRange ? "" : "   OUT OF RANGE"),
                   tp.inRange ? ident::Text : ident::Bad, sm, false);
            u.text(vx + 6 * s, vy + 48 * s, "LMB fire   V/RMB mode   M map   arrows aim   R reload", ident::TextMute, sm, false);
        } else {
            u.text(vx + 6 * s, vy + 27 * s, "WASD drive   Shift turbo   M map   F exit", ident::TextMute, sm, false);
        }
    }
    // ---- F5 structure view card (top left)
    if (settings_.debug.structureView != 0) {
        float sx = 8 * s, sy = 18 * s, sw = 240 * s, sh = 74 * s;
        u.identPanel(sx, sy, sw, sh, 0.86f);
        u.rect(sx, sy, 2 * hair, sh, (lastStructInfo_.collapseArmed || lastStructInfo_.toppleTriggered) ? ident::Bad : ident::Accent);
        const char* modeStr = settings_.gameplay.structuralRealism == 0 ? "Off"
                            : settings_.gameplay.structuralRealism == 1 ? "Low"
                            : settings_.gameplay.structuralRealism == 2 ? "Medium" : "High";
        u.text(sx + 6 * s, sy + 4 * s, fmt("STRUCTURE VIEW  %s   realism %s", keyOf(ACT_STRUCTURE_VIEW).c_str(), modeStr), ident::Text, sm, false);
        if (lastStructInfo_.valid) {
            u.text(sx + 6 * s, sy + 15 * s, fmt("Building #%u  %s  (%.0f t)", lastStructInfo_.buildingId, StructuralManager::buildingKindName(lastStructInfo_.kind), lastStructInfo_.massTonnes),
                   ident::TextDim, sm, false);
            u.text(sx + 6 * s, sy + 26 * s, fmt("Elem %d  Gnd %d  Susp %d  Fail %d", lastStructInfo_.elemCount, lastStructInfo_.groundedCount,
                                                lastStructInfo_.unsupportedCount, lastStructInfo_.failingCount), ident::TextDim, sm, false);
            uint32_t sfCol = lastStructInfo_.minSafetyFactor < 1.0f ? ident::Bad : (lastStructInfo_.minSafetyFactor < 1.5f ? ident::Warn : ident::Good);
            u.text(sx + 6 * s, sy + 37 * s, fmt("Min SF %.2f   Max Load %.0f%%", lastStructInfo_.minSafetyFactor, lastStructInfo_.maxUtilization * 100.0f), sfCol, sm, false);
            if (lastStructInfo_.toppleTriggered)
                u.text(sx + 6 * s, sy + 48 * s, "STATUS: COLLAPSE IN PROGRESS!", ident::Bad, sm, false);
            else if (lastStructInfo_.collapseArmed)
                u.text(sx + 6 * s, sy + 48 * s, fmt("STATUS: COLLAPSE ARMED (%.2fs)", lastStructInfo_.collapseTimer), ident::Bad, sm, false);
            else if (lastStructInfo_.failingCount > 0 || lastStructInfo_.unsupportedCount > 0)
                u.text(sx + 6 * s, sy + 48 * s, "STATUS: OVERLOADED / UNSUPPORTED", ident::Warn, sm, false);
            else
                u.text(sx + 6 * s, sy + 48 * s, "STATUS: STABLE (Blue=Gnd Grn->Red=Load Mag=Susp)", ident::Good, sm, false);
        } else {
            u.text(sx + 6 * s, sy + 18 * s, "Aim at a loaded building within 120 m", ident::TextMute, sm, false);
            u.text(sx + 6 * s, sy + 29 * s, "to inspect its load-bearing graph.", ident::TextMute, sm, false);
        }
    }
    (void)H;
}

void Game::drawHqTerminal() {
    static int hqTab = 0; // 0 = Contracts, 1 = Upgrades & Unlocks
    Ui& u = ui_;
    float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    int sm = std::max(1, (int)s - 1);
    u.rect(0, 0, W, H, col::rgba(0, 0, 0, 165));
    float pw = std::min(W - 16 * s, 440 * s), ph = std::min(H - 16 * s, 320 * s);
    float px = std::floor((W - pw) * 0.5f), py = std::floor((H - ph) * 0.5f);
    u.panel(px, py, pw, ph);
    std::string hdr = campaign_.isSandbox()
        ? "HQ TERMINAL  |  SANDBOX MODE (ALL UNLOCKED)"
        : fmt("HQ TERMINAL  |  COMPANY  $%d  |  RANK %d (%d XP)  |  DONE %d",
              campaign_.profile().money, campaign_.profile().rank,
              campaign_.profile().xp, campaign_.profile().contractsCompleted);
    u.textCentered(W * 0.5f, py + 7 * s, hdr, col::Yellow, (int)s);

    // Tabs
    float ty = py + 22 * s, th = 16 * s, tw = (pw - 24 * s) * 0.5f;
    if (u.button("hq_t0", px + 8 * s, ty, tw, th, hqTab == 0 ? "[Contracts Board]" : "Contracts Board")) hqTab = 0;
    if (u.button("hq_t1", px + 12 * s + tw, ty, tw, th, hqTab == 1 ? "[Upgrades & Unlocks]" : "Upgrades & Unlocks")) hqTab = 1;

    float cy = ty + th + 8 * s;
    float cw = pw - 16 * s;

    if (hqTab == 0) {
        if (campaign_.hasActive()) {
            const Contract& c = campaign_.active();
            u.text(px + 10 * s, cy, fmt("ACTIVE: %s (Tier %d) - Reward $%d + Bonus $%d", c.title.c_str(), c.tier, c.baseReward, c.bonusReward), col::Green, sm);
            cy += 11 * s;
            u.text(px + 10 * s, cy, "Bonus: " + c.bonusDesc, col::Gray, sm);
            if (u.button("hq_abandon", px + pw - 96 * s, cy - 10 * s, 86 * s, 16 * s, "Abandon")) {
                campaign_.abandonContract();
                bots_.clear();
            }
            cy += 14 * s;
        }
        const auto& board = campaign_.board();
        for (int i = 0; i < (int)board.size() && i < 5; ++i) {
            const Contract& c = board[i];
            float ry = cy + i * 38 * s;
            u.rect(px + 8 * s, ry, cw, 34 * s, col::rgba(28, 34, 42, 210));
            u.frame(px + 8 * s, ry, cw, 34 * s, s, col::rgba(80, 100, 120, 180));
            u.text(px + 12 * s, ry + 4 * s, fmt("#%d %s  [Tier %d]  $%d (+$%d)", c.id, c.title.c_str(), c.tier, c.baseReward, c.bonusReward), col::White, sm);
            u.text(px + 12 * s, ry + 15 * s, fmt("Type: %s | Par %.0fs | Bonus: %s", Campaign::contractTypeName(c.type), c.parTime, c.bonusDesc.c_str()), col::Gray, sm);
            char bid[24]; std::snprintf(bid, sizeof(bid), "hq_acc_%d", i);
            if (u.button(bid, px + cw - 68 * s, ry + 8 * s, 70 * s, 18 * s, "Accept")) {
                if (campaign_.startContract(i)) {
                    startContractEncounter();
                    hqOpen_ = false;
                }
            }
        }
        if (u.button("hq_ref", px + 8 * s, py + ph - 26 * s, 110 * s, 18 * s, "Refresh Board")) {
            campaign_.refreshBoard((uint32_t)(time_ * 1000.0) + 17u);
        }
    } else {
        if (campaign_.isSandbox()) {
            u.text(px + 10 * s, cy, "Sandbox Mode: every upgrade is automatically at Max Tier 4 and all hardware is unlocked!", col::Green, sm);
            cy += 14 * s;
        }
        for (int i = 0; i < (int)UpgradeTrack::Count; ++i) {
            UpgradeTrack tr = (UpgradeTrack)i;
            int lvl = campaign_.upgradeLevel(tr);
            int cost = campaign_.upgradeCost(tr);
            float ry = cy + i * 24 * s;
            std::string lbl = fmt("%s  [Tier %d/4]", Campaign::upgradeTrackName(tr), lvl);
            u.text(px + 10 * s, ry + 4 * s, lbl, col::White, sm);
            char bid[24]; std::snprintf(bid, sizeof(bid), "hq_upg_%d", i);
            std::string btn = (lvl >= 4) ? "MAXED" : fmt("Upgrade $%d", cost);
            if (u.button(bid, px + cw - 92 * s, ry, 96 * s, 18 * s, btn.c_str())) {
                if (campaign_.buyUpgrade(tr)) hint(std::string("Upgraded ") + Campaign::upgradeTrackName(tr), 2.5f);
                else if (!campaign_.isSandbox()) hint("Not enough funds or already maxed.", 2.0f);
            }
        }
        float uy = cy + (int)UpgradeTrack::Count * 24 * s + 6 * s;
        if (u.button("hq_bm21", px + 8 * s, uy, 195 * s, 20 * s,
                     campaign_.canUseBm21() ? "BM-21 Grad: UNLOCKED" : "Unlock BM-21 Grad ($4500)")) {
            if (campaign_.unlockBm21()) hint("BM-21 Grad unlocked at airbase!", 3.0f);
            else if (!campaign_.canUseBm21()) hint("Need $4500 to unlock BM-21 Grad.", 2.0f);
        }
        if (u.button("hq_icbm", px + 210 * s, uy, 195 * s, 20 * s,
                     campaign_.canUseIcbm() ? "ICBM Silo: UNLOCKED" : "Unlock ICBM Silo ($12000)")) {
            if (campaign_.unlockIcbm()) hint("ICBM Silo unlocked. Press [" + keyOf(ACT_ICBM) + "] to target and launch.", 3.0f);
            else if (!campaign_.canUseIcbm()) hint("Need $12000 to unlock ICBM Silo.", 2.0f);
        }
    }

    if (u.button("hq_close", px + pw - 88 * s, py + ph - 26 * s, 80 * s, 18 * s, ("Close [" + keyOf(ACT_HQ) + "]").c_str())) {
        hqOpen_ = false;
    }
}


void Game::drawTacticalMap() {
    Ui& u = ui_;
    float W = (float)u.width(), H = (float)u.height(), s = (float)u.scale();
    int sm = std::max(1, (int)s - 1);
    u.rect(0, 0, W, H, col::rgba(6, 10, 14, 220));

    float margin = 10 * s;
    float sideW = 165 * s;
    float mapSize = std::min(H - margin * 2 - 22 * s, W - sideW - margin * 3);
    float mx = margin, my = margin + 18 * s;
    float sx = mx + mapSize + margin;

    u.text(mx, margin + 2 * s, fmt("TACTICAL STRIKE MAP (%.1f KM — %s)  |  Click map to place target  |  [M/ESC] Close", activeMap_.sizeMeters / 1000.0f, activeMap_.displayName.c_str()), col::Yellow, (int)s);
    u.rect(mx, my, mapSize, mapSize, col::rgba(14, 34, 56, 255));
    u.frame(mx, my, mapSize, mapSize, s, col::rgba(100, 160, 210, 230));

    // World span visible across the square map (default 4000m..8000m, zoomable 0.5x..6x)
    float viewSpan = std::max(600.0f, activeMap_.sizeMeters) / std::clamp(mapZoom_, 0.5f, 8.0f);
    float halfSpan = viewSpan * 0.5f;
    auto worldToMap = [&](float wx, float wz, float& px, float& py) -> bool {
        float nx = (wx - (mapCenterX_ - halfSpan)) / viewSpan;
        float nz = (wz - (mapCenterZ_ - halfSpan)) / viewSpan;
        px = mx + nx * mapSize;
        py = my + nz * mapSize;
        return nx >= 0.0f && nx <= 1.0f && nz >= 0.0f && nz <= 1.0f;
    };

    // 1. Top-down terrain heightmap render (48x48 grid: water, beach, land, hills)
    if (sim_) {
        const int G = 48;
        float cell = mapSize / G;
        float sea = sim_->data().terrain.seaLevel;
        for (int gz = 0; gz < G; ++gz) {
            float wz = (mapCenterZ_ - halfSpan) + (gz + 0.5f) * (viewSpan / G);
            for (int gx = 0; gx < G; ++gx) {
                float wx = (mapCenterX_ - halfSpan) + (gx + 0.5f) * (viewSpan / G);
                float h = sim_->terrain().height(wx, wz);
                uint32_t c;
                if (activeMap_.hasWater && h < sea - 0.2f) c = col::rgba(18, 52, 86, 255);
                else if (h < sea + 2.0f) c = col::rgba(176, 158, 114, 255);
                else {
                    int gcol = std::clamp((int)(70 + (h - sea) * 2.2f), 55, 165);
                    c = col::rgba(gcol - 14, gcol + 6, gcol - 22, 255);
                }
                u.rect(mx + gx * cell, my + gz * cell, cell + 0.6f, cell + 0.6f, c);
            }
        }
        // 2. City voxel buildings overlay
        for (const auto& b : sim_->data().buildings) {
            float bx, by;
            if (!worldToMap((b.x0 + b.x1) * 0.5f, (b.z0 + b.z1) * 0.5f, bx, by)) continue;
            float bw = std::max(2.0f, (std::fabs(b.x1 - b.x0) / viewSpan) * mapSize);
            float bd = std::max(2.0f, (std::fabs(b.z1 - b.z0) / viewSpan) * mapSize);
            u.rect(bx - bw * 0.5f, by - bd * 0.5f, bw, bd, col::rgba(130, 134, 140, 220));
        }
        // 3. POIs (Airbase/HQ, Harbor, ICBM Pad)
        for (const auto& p : sim_->data().pois) {
            float px, py;
            if (!worldToMap(p.x, p.z, px, py)) continue;
            u.rect(px - 2 * s, py - 2 * s, 4 * s, 4 * s, col::rgba(90, 220, 255, 240));
            u.text(px + 3 * s, py - 3 * s, p.name, col::White, std::max(1, sm - 1));
        }
    }

        // 3b. Phase 8 objective & exit markers on tactical map
        for (const auto& o : objectives_.objectives()) {
            if (o.state != ObjState::Active) continue;
            Vec3 wp = (o.def.type == world::ObjectiveType::StealExtract && o.itemCarried) ? o.def.exitPos : o.def.targetPos;
            float ox, oy;
            if (worldToMap(wp.x, wp.z, ox, oy)) {
                uint32_t oc = (o.def.type == world::ObjectiveType::StealExtract && o.itemCarried) ? col::Green : (o.def.optional ? col::rgba(120, 210, 255) : col::Yellow);
                u.frame(ox - 4 * s, oy - 4 * s, 8 * s, 8 * s, s, oc);
                u.text(ox + 5 * s, oy - 3 * s, o.itemCarried ? "EXIT" : "OBJ", oc, sm);
            }
        }
    // 4. Player & BM-21 position markers
    Vec3 fp = focusPoint();
    float plx, ply;
    if (worldToMap(fp.x, fp.z, plx, ply)) {
        u.rect(plx - 3 * s, ply - 3 * s, 6 * s, 6 * s, col::Green);
        u.text(plx + 4 * s, ply - 3 * s, "YOU", col::Green, sm);
    }
    if (const Vehicle* bm = vehicles_.findBm21()) {
        float bx, by;
        if (worldToMap(bm->pos.x, bm->pos.z, bx, by)) {
            u.rect(bx - 3 * s, by - 3 * s, 6 * s, 6 * s, col::rgba(255, 165, 40));
            u.text(bx + 4 * s, by + 2 * s, "BM-21", col::Yellow, sm);
        }
    }

    // 5. Left-click inside map sets target marker
    if (u.clickInRect(mx, my, mapSize, mapSize)) {
        float nx = (u.mouseX() - mx) / mapSize;
        float nz = (u.mouseY() - my) / mapSize;
        float wx = (mapCenterX_ - halfSpan) + nx * viewSpan;
        float wz = (mapCenterZ_ - halfSpan) + nz * viewSpan;
        float wy = sim_ ? sim_->terrain().height(wx, wz) : 0.0f;
        mapTarget_ = Vec3(wx, wy, wz);
        mapHasTarget_ = true;
        audio_->play2D(SND_UI_CLICK, 0.7f);
    }

    // 6. Draw target crosshair & dispersion circle on map
    float bmRange = 0.0f, bmTof = 0.0f, bmYaw = 0.0f, bmPitch = 0.0f;
    bool bmInRange = false;
    if (mapHasTarget_) {
        if (const Vehicle* bm = vehicles_.findBm21()) {
            bmInRange = VehicleSystem::solveBallisticAim(bm->pos, mapTarget_, Vec3(1.5f, 0, 0.5f), sim_.get(),
                                                         bmYaw, bmPitch, bmTof, bmRange);
        }
        float tx, ty;
        if (worldToMap(mapTarget_.x, mapTarget_.z, tx, ty)) {
            float dispM = std::max(8.0f, bmRange * VehicleSystem::kGradDispersionRad);
            float dispPx = std::max(6.0f * s, (dispM / viewSpan) * mapSize);
            uint32_t tc = (mapMode_ == 0 && !bmInRange) ? col::Red : col::Yellow;
            u.frame(tx - dispPx, ty - dispPx, dispPx * 2.0f, dispPx * 2.0f, s, tc);
            u.rect(tx - 6 * s, ty - 1, 12 * s, 2, col::Red);
            u.rect(tx - 1, ty - 6 * s, 2, 12 * s, col::Red);
        }
    }

    // 7. Right sidebar: Strike Mode, Pan/Zoom, Ballistic Readout & Launch Buttons
    float cy = my;
    u.panel(sx, my, sideW, mapSize);
    float bx = sx + 6 * s, bw = sideW - 12 * s, bh = 18 * s;
    cy += 6 * s;
    u.text(bx, cy, "STRIKE SYSTEM:", col::Yellow, sm); cy += 11 * s;
    if (u.button("tm_m0", bx, cy, bw, bh, mapMode_ == 0 ? "[BM-21 Grad Strike]" : "BM-21 Grad Strike")) mapMode_ = 0;
    cy += bh + 3 * s;
    if (u.button("tm_m1", bx, cy, bw, bh, mapMode_ == 1 ? "[B-52 Bombing Run]" : "B-52 Bombing Run")) mapMode_ = 1;
    cy += bh + 3 * s;
    if (u.button("tm_m2", bx, cy, bw, bh, mapMode_ == 2 ? "[ICBM Strategic]" : "ICBM Strategic")) mapMode_ = 2;
    cy += bh + 8 * s;

    // Zoom & Pan controls
    u.text(bx, cy, fmt("ZOOM %.1fx (Span %.0fm)", mapZoom_, viewSpan), col::Gray, sm); cy += 10 * s;
    float hw = (bw - 4 * s) * 0.5f;
    if (u.button("tm_zi", bx, cy, hw, bh, "Zoom +")) mapZoom_ = std::min(8.0f, mapZoom_ * 1.4f);
    if (u.button("tm_zo", bx + hw + 4 * s, cy, hw, bh, "Zoom -")) mapZoom_ = std::max(0.5f, mapZoom_ / 1.4f);
    cy += bh + 3 * s;
    float step = viewSpan * 0.2f;
    if (u.button("tm_pn", bx, cy, hw, bh, "Pan N")) mapCenterZ_ -= step;
    if (u.button("tm_ps", bx + hw + 4 * s, cy, hw, bh, "Pan S")) mapCenterZ_ += step;
    cy += bh + 3 * s;
    if (u.button("tm_pw", bx, cy, hw, bh, "Pan W")) mapCenterX_ -= step;
    if (u.button("tm_pe", bx + hw + 4 * s, cy, hw, bh, "Pan E")) mapCenterX_ += step;
    cy += bh + 8 * s;

    if (mapHasTarget_) {
        u.text(bx, cy, fmt("TGT X=%.0f Z=%.0f", mapTarget_.x, mapTarget_.z), col::White, sm); cy += 10 * s;
        u.text(bx, cy, fmt("ELEV %.1fm | RNG %.0fm", mapTarget_.y, bmRange), col::White, sm); cy += 10 * s;
        if (mapMode_ == 0) {
            u.text(bx, cy, fmt("TOF %.1fs | DISP +/-%.0fm", bmTof, std::max(8.0f, bmRange * VehicleSystem::kGradDispersionRad)),
                   bmInRange ? col::Green : col::Red, sm);
            cy += 11 * s;
            if (!bmInRange) {
                u.text(bx, cy, "OUT OF RANGE (120-4200m)", col::Red, sm); cy += 11 * s;
            }
            if (u.button("tm_fire_bm", bx, cy, bw, bh, "BM-21: AIM & FIRE SALVO")) {
                if (!campaign_.canUseBm21()) hint("BM-21 Grad locked in Company mode (unlock at HQ [" + keyOf(ACT_HQ) + "]).", 3.5f);
                else if (vehicles_.setBm21MapTarget(mapTarget_, Vec3(1.5f, 0, 0.5f), sim_.get(), true)) {
                    hint(fmt("BM-21 locked & firing! Range %.0fm, TOF %.1fs", bmRange, bmTof), 4.0f);
                    mapOpen_ = false;
                } else hint("Target is out of BM-21 range (120m - 4200m)!", 3.0f);
            }
            cy += bh + 3 * s;
            if (u.button("tm_aim_bm", bx, cy, bw, bh, "BM-21: Lock Aim Only")) {
                vehicles_.setBm21MapTarget(mapTarget_, Vec3(1.5f, 0, 0.5f), sim_.get(), false);
                hint("BM-21 launcher slewing to map target.", 3.0f);
            }
        } else if (mapMode_ == 1) {
            if (u.button("tm_b52", bx, cy, bw, bh, "CALL B-52 BOMBING RUN")) {
                callB52BombingRun(mapTarget_);
                mapOpen_ = false;
            }
        } else {
            if (u.button("tm_icbm", bx, cy, bw, bh, "AUTHORIZE ICBM LAUNCH")) {
                if (!campaign_.canUseIcbm()) hint("ICBM Silo locked in Company mode (unlock at HQ [" + keyOf(ACT_HQ) + "]).", 3.5f);
                else {
                    vehicles_.setIcbmTarget(mapTarget_);
                    if (vehicles_.launchIcbm()) {
                        hint("ICBM LAUNCH AUTHORIZED - 3.5s countdown!", 4.5f);
                        campaign_.sayRadio("HQ: Launch confirmed! Minuteman III clearing silo.");
                        audio_->play2D(SND_ICBM_LAUNCH, 1.0f, 1.0f);
                        mapOpen_ = false;
                    }
                }
            }
        }
    } else {
        u.text(bx, cy, "Left-click anywhere on the", col::Gray, sm); cy += 10 * s;
        u.text(bx, cy, "map to set strike target.", col::Gray, sm);
    }

    if (u.button("tm_close", bx, my + mapSize - bh - 6 * s, bw, bh, ("Close Map [" + keyOf(ACT_TACTICAL_MAP) + "]").c_str())) mapOpen_ = false;
}

}  // namespace ag
