// Game side of the weather: drives WeatherSystem, feeds the rain to the water simulation,
// applies lightning strikes (voxels, fire, sparks, light, thunder, shake), tints the lighting,
// fills the renderer's weather frame data and plays the rain ambience.
#include <algorithm>
#include <cmath>

#include "core/Log.h"
#include "game/Game.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

// How open the camera is to the sky: 1 in the open, 0 under a roof. Five short columns
// (centre and 1.5 m around) are scanned upward through the voxels for 40 m.
float Game::cameraSkyOpen() const {
    if (!sim_) return 1.0f;
    const VoxelWorld& V = sim_->voxels();
    static const float off[5][2] = {{0, 0}, {1.5f, 0}, {-1.5f, 0}, {0, 1.5f}, {0, -1.5f}};
    int open = 0;
    for (const auto& o : off) {
        int x = (int)std::floor((camPos_.x + o[0]) / VS), z = (int)std::floor((camPos_.z + o[1]) / VS);
        int y0 = (int)std::floor(camPos_.y / VS) + 1;
        bool blocked = false;
        for (int y = y0; y < y0 + 160 && !blocked; ++y) blocked = V.get(x, y, z) != 0;
        open += blocked ? 0 : 1;
    }
    return open / 5.0f;
}

void Game::updateWeather(float dt) {
    if (!sim_) return;
    double t0 = nowSeconds();
    static const float coverage[4] = {0.18f, 0.42f, 0.6f, 0.82f};
    float base = coverage[std::clamp(settings_.gameplay.weather, 0, 3)];
    bool paused = state_ == GameState::Paused;
    Vec3 focus = state_ == GameState::Playing || state_ == GameState::Dead ? focusPoint() : camPos_;
    weather_.update(paused ? 0.0f : dt, settings_.gameplay.dynamicWeather != 0, base, focus, &sim_->data());
    const WeatherOutputs& w = weather_.out();
    // the storm fills craters, gutters and streets through the shallow-water simulation (not
    // behind the main menu: the showcase must leave the player's world exactly as it was)
    // Keep rain wetness purely on the shader wetSurface/wetLighting layer (do not flood terrain with a white WaterSim sheet)
    sim_->waterSim().setRainIntensity(w.rain);
    // the sea follows the weather: a calm swell in fair weather, a heavy one under a storm
    sim_->waterSim().setSeaState(std::clamp(0.25f + w.windSpeed / 30.0f + 0.45f * w.storm, 0.0f, 1.0f));
    // lightning strikes (in the menu showcase: light and sound only, no damage)
    for (const StrikeEvent& e : weather_.strikes()) {
        StrikeResult r = showcaseActive_ ? StrikeResult{} : applyStrike(*sim_, e);
        playThunder(*audio_, e);
        float d = length(e.point - camPos_);
        if (r.loaded || d < 600.0f) {
            Vec3 up(0, 1, 0);
            particles_.sparks(e.point + Vec3(0, 0.3f, 0), up, 90, 16.0f);
            particles_.sparks(e.point + Vec3(0, 0.6f, 0), normalize(Vec3(0.4f, 1, 0.2f)), 40, 11.0f);
            particles_.smokePuff(e.point + Vec3(0, 0.8f, 0), 2.2f, 0.65f);
            particles_.flame(e.point + Vec3(0, 0.2f, 0), up, 1.4f);
            particles_.light(e.point + Vec3(0, 2.0f, 0), Vec3(0.75f, 0.85f, 1.0f) * 90.0f, 70.0f, 0.35f);
            particles_.light(e.point + Vec3(0, 1.0f, 0), Vec3(1.0f, 0.55f, 0.2f) * 12.0f, 14.0f, 2.5f);
        }
        if (d < 160.0f) audio_->play(SND_LIGHTNING_SIZZLE, e.point, 1.1f, rng_.range(0.9f, 1.1f), SndCat::Effects, 25.0f);
        if (d < 260.0f) shake(0.42f * (1.0f - d / 260.0f));
        lastStrikeDist_ = d;
        logf("weather: lightning %s at %.0f %.0f %.0f, %.0f m away (thunder in %.1f s), %d voxels, fire %s",
             e.onStructure ? "on a building" : "on the ground", e.point.x, e.point.y, e.point.z, d, e.thunderDelay, r.removed,
             r.ignited ? "yes" : "no");
    }
    weather_.strikes().clear();
    // rain on the lens: builds while looking up into the rain in the open, dries when sheltered
    float open = cameraSkyOpen();
    skyOpen_ += (open - skyOpen_) * std::min(1.0f, dt * 3.0f);
    float want = settings_.effects.lensDrops && state_ != GameState::Paused && myPlane_ < 0
                     ? w.rain * skyOpen_ * std::clamp(camFwd_.y * 1.6f + 0.55f, 0.0f, 1.0f)
                     : 0.0f;
    lens_ += (want - lens_) * std::min(1.0f, dt * (want > lens_ ? 0.6f : 0.35f));
    weatherMs_ = (float)((nowSeconds() - t0) * 1000.0);
}

// Storm light: the sun fades behind a kilometre of cloud, the ambient turns cold and flat, rain
// fog closes the distance in, auto exposure is held down so it stays dark; lightning briefly
// becomes the key light (with shadows) from the direction of the channel.
void Game::applyWeatherLighting(SceneLighting& L) {
    const WeatherOutputs& w = weather_.out();
    L.cloudCoverage = w.coverage;
    float st = w.storm;
    float overcast = std::clamp((w.coverage - 0.65f) / 0.35f, 0.0f, 1.0f);
    float day = 1.0f - L.night;
    float sunKeep = std::max(0.28f * L.night, (1.0f - 0.55f * overcast) * (1.0f - 0.9f * st));
    L.sunColor = L.sunColor * sunKeep;
    Vec3 stormAmb = Vec3(0.105f, 0.118f, 0.135f) * day + Vec3(0.015f, 0.019f, 0.028f);
    L.ambientSky = lerp(L.ambientSky, stormAmb, std::min(1.0f, st * 1.1f));
    L.ambientGround = lerp(L.ambientGround, stormAmb * 0.7f, std::min(1.0f, st * 1.1f));
    Vec3 stormFog = Vec3(0.30f, 0.33f, 0.37f) * day + Vec3(0.01f, 0.012f, 0.015f);
    L.fogColor = lerp(L.fogColor, stormFog, std::min(1.0f, w.fog));
    L.fogDensity *= 1.0f + w.fog * 5.5f;
    L.skyZenith = lerp(L.skyZenith, stormAmb * 1.5f, st);
    L.skyHorizon = lerp(L.skyHorizon, stormFog, st);
    L.exposureMax = L.exposureMax + (std::min(L.exposureMax, 2.4f) - L.exposureMax) * st;
    L.exposureKey = L.exposureKey * (1.0f - 0.3f * st);
    L.windX = w.windDir.x * w.windSpeed * 2.2f;
    L.windZ = w.windDir.y * w.windSpeed * 2.2f;
    flashLight_ = 0;
    if (w.flash > 0.02f) {
        float d = length(w.flashPos - camPos_);
        float k = std::clamp(1.6f / (1.0f + (d / 900.0f) * (d / 900.0f)), 0.12f, 1.6f);
        flashLight_ = w.flash * k;
        Vec3 dir = w.flashPos - camPos_;
        dir.y = std::max(dir.y, length(Vec3(dir.x, 0, dir.z)) * 0.45f);
        Vec3 fd = normalize(dir);
        Vec3 fc = Vec3(0.74f, 0.82f, 1.0f) * (flashLight_ * 7.5f);
        // the flash takes over as the shadow-casting key light while it is the stronger one
        if (length(fc) > length(L.sunColor)) L.sunDir = fd;
        L.sunColor = L.sunColor + fc;
        L.ambientSky = L.ambientSky + Vec3(0.5f, 0.56f, 0.7f) * flashLight_ * 0.6f;
    }
}

void Game::weatherFrame(FrameData& F) {
    const WeatherOutputs& w = weather_.out();
    WeatherFrame& W = F.weather;
    W.wetness = w.wetness;
    W.rain = w.rain;
    W.storm = w.storm;
    W.flash = std::max(flashLight_, w.flash * 0.35f);
    W.puddles = w.puddles;
    W.flashPos = w.flashPos;
    W.wind = Vec2(w.windDir.x * w.windSpeed, w.windDir.y * w.windSpeed);
    W.lens = lens_;
    W.sunshower = w.sunshower;
    // A primary bow (42 deg around the antisolar point) shows above the horizon only while the
    // sun is lower than 42 deg; it needs the sun out (not night, not behind a storm deck) and
    // rain in the sunlight between the viewer and the far side of the sky.
    {
        const SceneLighting& L = F.light;
        float elev = std::asin(std::clamp(normalize(L.trueSunDir).y, -1.0f, 1.0f)) * 57.29578f;
        float geom = std::clamp((42.0f - elev) / 10.0f, 0.0f, 1.0f) * std::clamp((elev + 1.0f) / 4.0f, 0.0f, 1.0f);
        W.rainbow = w.sunshower * geom * (1.0f - L.night) * (1.0f - w.storm) * (w.flash > 0.05f ? 0.0f : 1.0f);
    }
    W.bolts.clear();
    for (const Bolt& b : weather_.bolts()) {
        float br = b.brightness(b.age);
        if (br < 0.01f) continue;
        for (const BoltSegment& s : b.segments) {
            BoltSegment o = s;
            o.intensity = s.intensity * br;
            W.bolts.push_back(o);
        }
    }
}

void Game::weatherAudio() {
    const WeatherOutputs& w = weather_.out();
    float rain = w.rain;
    float outVol = rain * (0.25f + 0.75f * skyOpen_) * 0.95f;
    float roofVol = rain * (1.0f - skyOpen_) * 0.9f + rain * 0.1f;
    if (rain > 0.01f) {
        if (!rainVoice_) rainVoice_ = audio_->loop(SND_RAIN_LOOP, camPos_, 0.0f, false, SndCat::Ambience);
        if (!rainRoofVoice_) rainRoofVoice_ = audio_->loop(SND_RAIN_ROOF_LOOP, camPos_, 0.0f, false, SndCat::Ambience);
        // heavier rain sounds denser and slightly lower
        if (rainVoice_) audio_->setVoice(rainVoice_, camPos_, outVol, 1.06f - rain * 0.1f);
        if (rainRoofVoice_) audio_->setVoice(rainRoofVoice_, camPos_, roofVol, 1.0f);
    } else {
        if (rainVoice_) { audio_->stopVoice(rainVoice_, 2.0f); rainVoice_ = 0; }
        if (rainRoofVoice_) { audio_->stopVoice(rainRoofVoice_, 2.0f); rainRoofVoice_ = 0; }
    }
}

}  // namespace ag
