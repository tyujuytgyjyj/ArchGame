#include <filesystem>
#include "game/Game.h"
#include "game/VoxelArsenalData.h"

#include "fx/CollapseFx.h"

#include <ctime>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/Log.h"
#include "world/PrefabLoader.h"

namespace ag {

const char* toolName(Tool t) {
    static const char* n[] = {"Explosives", "Rocket Launcher", "Rifle", "Wrecking Ball", "Car Launcher", "Hammer", "Water Hose", "Fire Extinguisher"};
    int i = (int)t;
    return (i >= 0 && i < (int)Tool::Count) ? n[i] : "?";
}

Game::Game() {}

Game::~Game() {
    if (loader_.joinable()) loader_.join();
    saveWorldState();
    if (sim_ && state_ != GameState::Loading && state_ != GameState::LoadFailed && !frame_.menuVideoBg) {
        clearBalls();
        player_.shutdown();
        vehicles_.shutdown(sim_.get());
        interiors_.shutdown(sim_->physics());
        props_.shutdown(sim_->physics());
    }
    particles_.setVolumeSmoke(nullptr);
    releaseMechanisms();
    sim_.reset();
    if (audio_) audio_->stop();
}

void Game::syncVolumeSmoke() {
    // While the world loads, the loader thread is still building the simulation: its smoke object is not there yet (and a failed
    // load leaves it half built). Nothing may touch it until the load has finished.
    if (!sim_ || state_ == GameState::Loading || state_ == GameState::LoadFailed) { particles_.setVolumeSmoke(nullptr); return; }
    VolumeSmoke& vs = sim_->volumeSmoke();
    int q = settings_.video.smokeQuality;
    for (const std::string& e : disabledFx_) if (e == "Volumetric smoke") q = 0;   // its shader did not compile on this PC: classic smoke
    if (q <= 0) {
        if (vs.enabled()) vs.setEnabled(false);
        particles_.setVolumeSmoke(nullptr);
        return;
    }
    if (!vs.enabled()) vs.setEnabled(true);
    if ((int)vs.quality() != q - 1) vs.setQuality((SmokeQuality)(q - 1));
    particles_.setVolumeSmoke(&vs);
}

void Game::saveSettings() {
    if (!settingsPath_.empty() && !settings_.save(settingsPath_)) logf("could not save %s", settingsPath_.c_str());
}

void Game::start(const std::string& worldDir, const std::string& settingsPath, bool startLoader) {
    worldDir_ = worldDir;
    settingsPath_ = settingsPath;
    if (!settings_.load(settingsPath_)) {
        logf("no settings file: using defaults (Low preset)");
        settings_ = Settings();
        saveSettings();
    } else if (!settings_.controls.migrationNote.empty()) {
        logf("settings: %s", settings_.controls.migrationNote.c_str());
        saveSettings();   // the migrated layout is written back once
    }
    overlay_ = settings_.debug.overlay != 0;
    audio_ = std::make_unique<Audio>();
    audio_->setScene(AudioScene::Loading);   // the real scene is chosen every frame from the game state (Game::audioSceneFor)
    audio_->start();
    {
        auto exists = [](const char* p) { FILE* f = std::fopen(p, "rb"); if (f) { std::fclose(f); return true; } return false; };
        menuVideoAvailable_ = exists("data/video/menu_showcase.mp4") || exists("../data/video/menu_showcase.mp4");
        if (menuVideoAvailable_) logf("game: pre-recorded menu showcase video detected (skipping live 3D menu showcase)");
    }
    // The official build never opens development content, not even through a world path on the command
    // line (the legacy-world fallback below would otherwise load it as the default city).
    {
        std::error_code ec0;
        world::MapInfo peek;
        std::string perr;
        std::filesystem::path pj = std::filesystem::path(worldDir_) / "map.json";
        if (std::filesystem::exists(pj, ec0) && world::parseMapJson(pj.string(), peek, perr) && peek.devOnly && !devEdition() && peek.id != "djen_djen_port") {
            logf("map '%s' is development-only content: refused (not a development build)", peek.id.c_str());
            worldDir_ = "world";
        }
    }
    // Phase 8: Scan maps/ catalog + compatibility shim for legacy world/
    mapCatalog_.scan(mapsRoot_, worldDir_, saveRoot_, devMapsRoot_);
    for (const auto& w : mapCatalog_.warnings()) logf("mapcatalog warning: %s", w.c_str());
    {
        std::error_code ec;
        std::filesystem::path directJson = std::filesystem::path(worldDir_) / "map.json";
        world::MapInfo parsed;
        std::string merr;
        bool directOk = std::filesystem::exists(directJson, ec) && world::parseMapJson(directJson.string(), parsed, merr);
        if (directOk) {
            parsed.mapDir = worldDir_;
            parsed.dataDir = worldDir_;
            parsed.saveDir = saveRoot_ + "/" + parsed.id;
            parsed.dataAvailable = true;
            parsed.progress.load(parsed.saveDir + "/progress.ini");
            activeMap_ = std::move(parsed);
        } else if (const world::MapInfo* cm = mapCatalog_.find("coastal_city")) {
            activeMap_ = *cm;
            if (!worldDir_.empty() && std::filesystem::exists(std::filesystem::path(worldDir_) / "world.manifest", ec)) {
                activeMap_.dataDir = worldDir_;
                activeMap_.dataAvailable = true;
            }
        } else {
            activeMap_ = world::MapCatalog::makeLegacyFallback(worldDir_, saveRoot_);
        }
        worldDir_ = activeMap_.dataDir;
        for (int i = 0; i < (int)mapCatalog_.maps().size(); ++i)
            if (mapCatalog_.maps()[i].id == activeMap_.id) { selectedMapIdx_ = i; break; }
        std::string mnote;
        if (world::MapCatalog::migrateLegacySave(saveRoot_, activeMap_.id, mnote)) logf("%s", mnote.c_str());
    }
    if (startLoader) beginLoading();
}

void Game::beginLoading() {
    state_ = GameState::Loading;
    loadDone_ = 0;
    loadProgress_ = 0.02f;
    if (sim_) {
        vehicles_.shutdown(sim_.get());
        props_.shutdown(sim_->physics());
        interiors_.shutdown(sim_->physics());
    }
    buildingEntities_.clear(sim_ ? &sim_->physics() : nullptr);
    portEntities_.clear();
    pureDevPrefabsLoaded_ = false;
    // the doors and the elevator hold the old simulation's physics bodies and smoke: they go before it does (this path also
    // serves /clear, /reset and the tutorial's restarts, which replace a running simulation)
    releaseMechanisms();
    particles_.setVolumeSmoke(nullptr);
    sim_ = std::make_unique<Simulation>(settings_);
    sim_->keepRenderMeshes = true;
    loader_ = std::thread([this] {
        std::string err;
        double t0 = nowSeconds();
        if (!sim_->init(worldDir_, err)) {
            loadError_ = err;
            loadDone_ = 2;
            return;
        }
        loadProgress_ = 0.3f;
        // preload around the airbase spawn (the game always starts there)
        const world::Poi* spawn = sim_->data().findPoi("spawn_player");
        Vec3 focus = spawn ? Vec3(spawn->x, spawn->y, spawn->z)
                           : ((activeMap_.spawnPos.x != 0.0f || activeMap_.spawnPos.z != 0.0f) ? activeMap_.spawnPos : Vec3(0.0f, 8.0f, 0.0f));
        float preloadR = std::min((float)settings_.video.renderDistance, (world::gVoxelSize <= 0.11f) ? 96.0f : 128.0f);
        sim_->preload(focus, preloadR);
        loadProgress_ = 1.0f;
        logf("world ready in %.1fs", nowSeconds() - t0);
        loadDone_ = 1;
    });
}

void Game::onLoaded() {
    if (loader_.joinable()) loader_.join();
    Simulation& S = *sim_;
    const bool isPortOrDev = (activeMap_.id == "djen_djen_port") || (devEdition() && activeMap_.devOnly);
    const bool pureDev = (isPortOrDev && activeMap_.pureVoxelTerrain);
    pureDevPrefabsLoaded_ = false;
    if (isPortOrDev && !worldDir_.empty()) {
        world::PrefabLoadStats pst;
        std::string perr;
        if (world::loadMapPrefabs(worldDir_, S.data(), pureDev, pst, perr)) {
            if (pst.manifestFound) {
                logf("prefabs: %d templates, %d instances added (%d skipped) from prefabs.json",
                     pst.templatesLoaded, pst.instancesAdded, pst.instancesSkipped);
                for (const std::string& wmsg : pst.warnings) {
                    logf("prefabs: SKIP %s", wmsg.c_str());
                }
                pureDevPrefabsLoaded_ = (pst.instancesAdded > 0);
            }
        } else {
            logf("prefabs: error loading prefabs.json: %s", perr.c_str());
        }
    }
    if (!pureDev || pureDevPrefabsLoaded_) {
        portEntities_.setSeaLevel(-1.5f);
        portEntities_.prepareRigs(S.data());
        props_.init(S.data(), S.destruction().materials());
    }
    if (!pureDev) {
        interiors_.init(S.data(), S.destruction().materials(), "data/furniture");
    }
    releaseMechanisms();
    scripts_ = std::make_unique<ScriptHost>();
    scripts_->onLog = [](const std::string& m) { logf("script: %s", m.c_str()); };
    scripts_->init("scripts");
    doors_ = std::make_unique<DoorSystem>(S.voxels(), S.physics(), S.destruction(), &S.volumeSmoke(), scripts_.get());
    if (isPortOrDev && !worldDir_.empty()) {
        std::filesystem::path mp = std::filesystem::path(worldDir_) / "building_entities.manifest";
        std::error_code ecBe;
        if (std::filesystem::exists(mp, ecBe)) {
            buildingEntities_.loadManifest(mp.string(), S.physics(), scripts_.get());
        }
    }
    if (activeMap_.id == "destruction_lab")
        if (const world::Building* tower = ElevatorSystem::findLabTower(S.data())) ElevatorSystem::claimLabTower(*tower, *doors_);
    elevatorRetry_ = 0.0f;
    for (uint32_t i = 0; i < S.data().scatter.size(); ++i) {
        const auto& sc = S.data().scatter[i];
        scatterGrid_[packVoxel((int)std::floor(sc.x / 64.0f), 0, (int)std::floor(sc.z / 64.0f))].push_back(i);
    }
    if (meshBank_.scatterBase < 0) buildScatterMeshes(meshBank_);
    buildPropLights();
    {
        // cars, trucks, buses, boats: everything with an engine (bus stops, containers stay)
        static const char* kPrefixes[] = {"sedan_", "suv_", "pickup_", "van_", "taxi_", "police_", "truck", "yacht_", "boat_"};
        const auto& tm = S.data().propTemplates;
        vehicleTemplate_.assign(tm.size(), 0);
        int nVeh = 0;
        for (size_t t = 0; t < tm.size(); ++t) {
            bool v = tm[t].name == "bus";
            for (const char* p : kPrefixes) v = v || tm[t].name.compare(0, std::strlen(p), p) == 0;
            vehicleTemplate_[t] = v ? 1 : 0;
            nVeh += v ? 1 : 0;
        }
        logf("menu: %d vehicle prop templates hidden behind the menu", nVeh);
    }
    shots_.clear();
    showcaseActive_ = false;
    demolitionDone_ = false;
    sand_ = std::make_unique<SandField>();
    std::string mapSaveDir = activeMap_.saveDir.empty() ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id)) : activeMap_.saveDir;
    sand_->init(mapSaveDir + "/sand", &S.data().terrain);
    S.waterSim().setSandField(sand_.get());
    coastalDebris_.init(S);
    if (!pureDev) interiors_.loadDeltas(mapSaveDir + "/interiors.bin");
    loadScatterState();
    loadWaterState();
    spawn_ = airbaseSpawn();
    player_.init(S.physics(), spawn_.feet + Vec3(0, 0.05f, 0), spawn_.yaw);
    if (!assetsLoaded_) {
        modelPak_.load("data/models.pak", meshBank_);
        initWeaponModels();
        loadAircraft();
        assetsLoaded_ = true;
    }
    campaign_.init(S.data().missionSites, "world_save/profile.sav");
    logf("init: vehicles...");
    vehicles_.init(meshBank_, modelPak_, sim_.get(), spawn_.feet, activeMap_.spawnIcbm, activeMap_.hasIcbmPos ? &activeMap_.icbmPos : nullptr, isPortOrDev && activeMap_.pureVoxelTerrain);
    logf("init: bots...");
    bots_.init(meshBank_);
    logf("init: aircraft...");
    placeAircraft(true);
    logf("init: complete");
    S.onFixedStep = [this](float dt) { fixedStep(dt); };
    S.destruction().impactHook = [this](const ContactEvent& e, float energy) {
        // props hit by heavy bodies are knocked loose
        for (int side = 0; side < 2; ++side) {
            uint64_t ud = side ? e.udB : e.udA;
            int pi = props_.instanceFromUserData(ud);
            if (pi >= 0 && energy > 8000.0f) {
                Vec3 v = (side ? e.normal : -e.normal) * std::min(20.0f, std::sqrt(energy) * 0.02f);
                props_.convert((uint32_t)pi, sim_->destruction(), sim_->physics(), v, rng_.unitSphere() * 2.0f);
            }
        }
        if (tagOf(e.udA) == BodyTag::Ball || tagOf(e.udB) == BodyTag::Ball) tutSig_.ballHits++;
        if (tagOf(e.udA) == BodyTag::Ball || tagOf(e.udB) == BodyTag::Ball)
            audio_->play(SND_BALL_HIT, e.point, std::min(1.5f, 0.4f + energy / 1.5e6f), rng_.range(0.85f, 1.1f));
    };
    if (settings_.gameplay.timeOfDay == 0 && activeMap_.timeOfDay > 0.0f) hours_ = activeMap_.timeOfDay;
    objectives_.init(activeMap_, settings_.video.preset, campaign_.isSandbox());
    menuOrbit_ = 0;
    {
        static const float coverage[4] = {0.18f, 0.42f, 0.6f, 0.82f};
        weather_.reset((uint32_t)(nowSeconds() * 1000.0) ^ 0x9E3779B9u, coverage[std::clamp(settings_.gameplay.weather, 0, 3)]);
        if (rainVoice_) { audio_->stopVoice(rainVoice_, 0.1f); rainVoice_ = 0; }
        if (rainRoofVoice_) { audio_->stopVoice(rainRoofVoice_, 0.1f); rainRoofVoice_ = 0; }
    }
    // The world's ambience loops belong to the gameplay audio scene only: they are (re)started by
    // updateAmbience() once a world scene is active, never while a menu or the loading screen is up.
    if (windVoice_) { audio_->stopVoice(windVoice_, 0.1f); windVoice_ = 0; }
    if (oceanVoice_) { audio_->stopVoice(oceanVoice_, 0.1f); oceanVoice_ = 0; }
    if (cityVoice_) { audio_->stopVoice(cityVoice_, 0.1f); cityVoice_ = 0; }
    if (enterAfterLoad_) {
        enterAfterLoad_ = false;
        enterPlaying();
    } else {
        state_ = GameState::MainMenu;
        // first launch of the app: the proving ground before anything else (Pause > Skip Tutorial)
        if (autoTutorial_ && !tutorialTried_ && !campaign_.profile().tutorialCompleted && mapCatalog_.find("proving_ground")) {
            if (autoOobe_ && !campaign_.profile().oobeCompleted) startOobe(true);
            else startTutorial();
        }
    }
}

bool Game::selectMap(const std::string& mapId, bool deployAfterLoad) {
    endMenuShowcase();
    const world::MapInfo* m = mapCatalog_.find(mapId);
    if (!m || !m->dataAvailable) return false;
    if (activeMap_.id == m->id && sim_ && state_ != GameState::Loading && state_ != GameState::LoadFailed) {
        activeMap_ = *m;
        objectives_.init(activeMap_, settings_.video.preset, campaign_.isSandbox());
        if (deployAfterLoad) enterPlaying();
        return true;
    }
    saveWorldState();
    if (loader_.joinable()) loader_.join();
    if (sim_ && state_ != GameState::Loading && state_ != GameState::LoadFailed && !frame_.menuVideoBg) {
        clearBalls();
        player_.shutdown();
        vehicles_.shutdown(sim_.get());
        interiors_.shutdown(sim_->physics());
        props_.shutdown(sim_->physics());
    } else {
        clearBalls();
    }
    charges_.clear(); rockets_.clear(); bombs_.clear(); bullets_.clear();
    planes_.clear(); myPlane_ = -1; scatterGrid_.clear(); scatterState_.clear(); coastalDebris_.clear();
    activeMap_ = *m;
    worldDir_ = activeMap_.dataDir;
    std::string mnote;
    if (world::MapCatalog::migrateLegacySave(saveRoot_, activeMap_.id, mnote)) logf("%s", mnote.c_str());
    particles_.setVolumeSmoke(nullptr);
    releaseMechanisms();
    sim_.reset();
    enterAfterLoad_ = deployAfterLoad;
    beginLoading();
    return true;
}

void Game::processObjectiveEvents() {
    auto evs = objectives_.drainEvents();
    for (const auto& ev : evs) {
        if (ev.type == ObjectiveEvent::SpawnGuards && sim_) {
            bots_.spawnEncounter(ev.pos, ev.count, 0, 2, settings_.video.preset, sim_.get());
        } else if (ev.type == ObjectiveEvent::AlarmStarted) {
            hint(ev.text, 5.0f);
            objBannerText_ = "ALARM ACTIVE — REACH EXTRACTION!";
            objBannerTimer_ = 4.0f;
            audio_->play2D(SND_UI_CLICK, 1.0f);
        } else if (ev.type == ObjectiveEvent::ObjCompleted) {
            hint("OBJECTIVE COMPLETE: " + ev.text, 4.5f);
            if (!campaign_.isSandbox() && (ev.rewardMoney > 0 || ev.rewardXp > 0)) {
                campaign_.profile().money += ev.rewardMoney;
                campaign_.profile().xp += ev.rewardXp;
                campaign_.profile().save(saveRoot_ + "/profile.sav");
            }
        } else if (ev.type == ObjectiveEvent::ObjFailed || ev.type == ObjectiveEvent::MissionFailed) {
            hint("FAILED: " + ev.text, 5.0f);
            objBannerText_ = "MISSION FAILED: " + ev.text;
            objBannerTimer_ = 6.0f;
        } else if (ev.type == ObjectiveEvent::MissionComplete) {
            objBannerText_ = ev.text;
            objBannerTimer_ = 8.0f;
            hint(ev.text, 6.0f);
            if (!campaign_.isSandbox()) {
                campaign_.profile().money += ev.rewardMoney;
                campaign_.profile().xp += ev.rewardXp;
                campaign_.profile().save(saveRoot_ + "/profile.sav");
            }
            // Persist per-map medal & best time
            activeMap_.progress.completions++;
            if (ev.medal > activeMap_.progress.bestMedal) activeMap_.progress.bestMedal = ev.medal;
            if (activeMap_.progress.bestTimeSec <= 0.0f || objectives_.elapsedSeconds() < activeMap_.progress.bestTimeSec)
                activeMap_.progress.bestTimeSec = objectives_.elapsedSeconds();
            if (!activeMap_.saveDir.empty()) activeMap_.progress.save(activeMap_.saveDir + "/progress.ini");
            if (world::MapInfo* cm = mapCatalog_.findMut(activeMap_.id)) cm->progress = activeMap_.progress;
        }
    }
}

void Game::enterPlaying() { beginSpawn(false); }

// Finds the light-emitting voxels of every prop template (lamp heads, signal lenses).
void Game::buildPropLights() {
    const auto& tmpls = sim_->data().propTemplates;
    const auto& pal = sim_->data().palette;
    const MaterialTables& mt = sim_->destruction().materials();
    propLights_.assign(tmpls.size(), PropLight());
    for (size_t t = 0; t < tmpls.size(); ++t) {
        const world::PropTemplate& T = tmpls[t];
        Vec3 sum, col;
        int n = 0;
        bool always = false;
        for (int y = 0; y < T.sy; ++y)
            for (int z = 0; z < T.sz; ++z)
                for (int x = 0; x < T.sx; ++x) {
                    uint8_t v = T.at(x, y, z);
                    if (!v) continue;
                    uint8_t fl = pal[v].flags;
                    if (!(fl & (world::PAL_NIGHT_LIGHT | world::PAL_ALWAYS_EMISSIVE))) continue;
                    sum += Vec3(x + 0.5f, y + 0.5f, z + 0.5f);
                    uint32_t c = mt.color[v];
                    col += Vec3((c & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, ((c >> 16) & 255) / 255.0f);
                    always = always || (fl & world::PAL_ALWAYS_EMISSIVE);
                    ++n;
                }
        if (!n) continue;
        PropLight& p = propLights_[t];
        p.has = true;
        p.always = always;
        p.local = sum / (float)n - Vec3(0, 1.0f, 0);   // just below the lamp head
        p.color = col / (float)n;
    }
    int lamps = 0;
    for (auto& p : propLights_) lamps += p.has;
    logf("lights: %d prop templates emit light", lamps);
}

void Game::setPaused(bool p) {
    if (p && state_ == GameState::Playing) {
        state_ = GameState::Paused;
        sim_->paused = true;
        if (in_) in_->releaseAll();
    } else if (!p && state_ == GameState::Paused) {
        state_ = GameState::Playing;
        settingsOpen_ = false;
        sim_->paused = false;
        saveSettings();
    }
}

void Game::hint(const std::string& s, float seconds) {
    if (portEntities_.isOccupied() && s.rfind("WASD Drive", 0) == 0) return;  // Phase 13: never duplicate live driving bar
    for (auto& h : hints_) {
        if (h.first == s) { h.second = seconds; return; }
    }
    hints_.push_back({s, seconds});
    if (hints_.size() > 2) hints_.erase(hints_.begin());
}

void Game::shake(float amount) { trauma_ = std::min(1.0f, trauma_ + amount * settings_.gameplay.cameraShake / 100.0f); }
void Game::rumble(float amount, float seconds) {
    // a stronger or longer rumble takes over; a weaker one under way keeps going
    float now = rumbleLeft_ > 0 ? rumbleAmp_ * std::sqrt(rumbleLeft_ / rumbleDur_) : 0.0f;
    if (amount <= now) return;
    rumbleAmp_ = amount;
    rumbleDur_ = rumbleLeft_ = std::max(0.2f, seconds);
}

// ----------------------------------------------------------------- update --

void Game::update(float dt, Input& in, int sw, int sh) {
    in_ = &in;
    const float maxFrameDt = settings_.gameplay.simTiming == 0 ? 0.25f : 0.1f;
    lastDt_ = std::min(dt, maxFrameDt);
    frame_.dt = lastDt_;
    screenW_ = sw;
    screenH_ = sh;
    dt = std::min(dt, maxFrameDt);
    particles_.setEffects(settings_.effects);
    syncVolumeSmoke();
    time_ += dt;
    frame_ = FrameData();
    frame_.dt = dt;
    ui_.begin(sw, sh, in, dt);
    audio_->setVolumes(settings_.audio.master / 100.0f, settings_.audio.effects / 100.0f, settings_.audio.ambience / 100.0f,
                       settings_.audio.ui / 100.0f);
    audio_->setMuted(!in.focused && settings_.audio.muteUnfocused);
    updateAudioScene();

    if (state_ == GameState::Loading) {
        int d = loadDone_.load();
        if (d == 1) onLoaded();
        else if (d == 2) {
            if (loader_.joinable()) loader_.join();
            state_ = GameState::LoadFailed;
            req_.message = "Could not load the city from '" + worldDir_ + "':\n" + loadError_ +
                           "\n\nGenerate it with tools/citygen (see README.md).";
            logf("load failed: %s", loadError_.c_str());
        }
    }

    bool esc = in.pressed[27] && !ui_.waitingForKey();
    {   // fullscreen works in every screen (menus included)
        int fk = settings_.controls.bind[ACT_FULLSCREEN];
        if (fk > 0 && fk < Input::kKeys && in.pressed[fk] && !ui_.waitingForKey() && !cmdOpen_) toggleFullscreen();
    }
    switch (state_) {
    case GameState::Loading:
    case GameState::LoadFailed:
        drawLoading();
        break;
    case GameState::Oobe:
        oobeTimer_ += dt;
        drawOobe();
        break;
    case GameState::MainMenu: {
        if (menuVideoAvailable_ && !recordShowcaseMode_) {
            frame_.menuVideoBg = true;
            endMenuShowcase();
        } else {
            Vec3 focus = updateMenuShowcase(dt);
            float simDt = demolitionDone_ && menuShot_ >= 0 && shots_[menuShot_].kind == 1 ? dt * 0.55f : dt;
            sim_->update(simDt, focus);
            propsAddedLast_ = props_.update(focus, sim_->physics());
            interiors_.update(focus, 0.016f, sim_->voxels(), sim_->destruction(), sim_->physics(), settings_);
            particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
            routeFx();
            if (recordShowcaseMode_ && !shots_.empty()) {
                if (menuShot_ == 0 && shotPhase_ == 1) recordSawShot0_ = true;
                if (recordSawShot0_ && recordPrevShot_ == (int)shots_.size() - 1 && menuShot_ == 0) {
                    recordShowcaseDone_ = true;
                }
                recordPrevShot_ = menuShot_;
            }
        }
        if (recordShowcaseMode_) {
            ui_.begin(sw, sh, in, dt);
        } else if (settingsOpen_) {
            if (esc) { settingsOpen_ = false; audio_->play2D(SND_UI_BACK); }
            else drawSettings();
        } else {
            drawMainMenu();
        }
        break;
    }
    case GameState::MapSelect:
    case GameState::Briefing: {
        if (menuVideoAvailable_ && !recordShowcaseMode_) {
            frame_.menuVideoBg = true;
        } else if (sim_) {
            Vec3 focus = updateMenuShowcase(dt);
            float simDt = demolitionDone_ && menuShot_ >= 0 && shots_[menuShot_].kind == 1 ? dt * 0.55f : dt;
            sim_->update(simDt, focus);
            particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
            routeFx();
        }
        if (esc) { state_ = (state_ == GameState::Briefing) ? GameState::MapSelect : GameState::MainMenu; audio_->play2D(SND_UI_BACK); }
        else if (state_ == GameState::MapSelect) drawMapSelect();
        else drawBriefing();
        break;
    }
    case GameState::Spawning:
        updateSpawning(dt);
        if (spawnPhase_ == 1) drawHud();
        drawSpawnOverlay();
        break;
    case GameState::Dead:
        deathTimer_ += dt;
        sim_->update(dt, player_.eye());
        particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
        routeFx();
        // the camera sinks and tilts
        camPos_ = player_.eye() - Vec3(0, std::min(1.2f, deathTimer_ * 1.5f), 0);
        camFwd_ = normalize(lerp(player_.forward(), Vec3(0, -0.4f, 0) + player_.flatForward(), std::min(1.0f, deathTimer_)));
        camUp_ = normalize(Vec3(0, 1, 0) + player_.right() * std::min(0.5f, deathTimer_ * 0.4f));
        drawDeathScreen();
        break;
    case GameState::Playing: {
        if (!photoShotNotice_.empty() && !photoShotPending_) {
            hint(std::string("Photo Mode saved (UI hidden): ") + photoShotNotice_, 2.5f);
            photoShotNotice_.clear();
        }
        const bool cleanPhotoFrame = photoShotPending_;
        if (cleanPhotoFrame) hints_.clear();
        // Minecraft-style command console: press T or '/' to open, type /clear to reset world & water
        if (cmdOpen_) {
            if (in.pressed[27]) {
                cmdOpen_ = false;
                cmdInput_.clear();
                audio_->play2D(SND_UI_BACK, 0.5f);
            } else if (in.pressed[13] || in.typed == 13) {
                std::string cmd = cmdInput_;
                cmdOpen_ = false;
                cmdInput_.clear();
                executeCommand(cmd);
            } else {
                if ((in.pressed[8] || in.typed == 8) && !cmdInput_.empty()) {
                    cmdInput_.pop_back();
                } else if (!cmdJustOpened_ && in.typed >= 32 && in.typed < 127 && cmdInput_.size() < 72) {
                    cmdInput_.push_back((char)in.typed);
                }
            }
            cmdJustOpened_ = false;
            Input emptyIn{};
            updatePlaying(dt, emptyIn);
            updateTutorial(dt);
            if (!cleanPhotoFrame && !settings_.gameplay.hideHud && !photoMode_) { drawHud(); drawTutorialHud(); }
            break;
        }
        const auto& gb = settings_.controls.bind;
        auto hot = [&](int a) { int k = gb[a]; return k > 0 && k < Input::kKeys && in.pressed[k]; };
        const bool flying = myPlane_ >= 0;
        if (!hqOpen_ && !mapOpen_ && !photoMode_ && (hot(ACT_CONSOLE) || hot(ACT_CONSOLE_SLASH))) {
            cmdOpen_ = true;
            cmdJustOpened_ = true;
            tutSig_.consoleOpens++;
            cmdInput_ = ((hot(ACT_CONSOLE) && gb[ACT_CONSOLE] == 0xBF) || (hot(ACT_CONSOLE_SLASH) && gb[ACT_CONSOLE_SLASH] == 0xBF)) ? "/" : "";
            audio_->play2D(SND_UI_CLICK, 0.5f);
            Input emptyIn{};
            updatePlaying(dt, emptyIn);
            if (!cleanPhotoFrame && !settings_.gameplay.hideHud) drawHud();
            break;
        }
        // global hotkeys (Settings > Controls > UI & Camera / World & Weather)
        if (hot(ACT_HQ)) {
            hqOpen_ = !hqOpen_;
            audio_->play2D(hqOpen_ ? SND_UI_CLICK : SND_UI_BACK, 0.7f);
        }
        if (hot(ACT_STRUCTURE_VIEW) && !hqOpen_) {
            settings_.debug.structureView = settings_.debug.structureView ? 0 : 1;
            hint(settings_.debug.structureView ? std::string("Structure View ON (green safe, red overloaded - ") + keyName(gb[ACT_STRUCTURE_VIEW]) + " hides)"
                                               : std::string("Structure View OFF"), 2.5f);
        }
        if (hot(ACT_PHOTO_MODE) && !hqOpen_) {
            photoMode_ = !photoMode_;
            if (photoMode_) {
                freeCamPos_ = camPos_;
                freeCamYaw_ = std::atan2(-camFwd_.x, -camFwd_.z);
                freeCamPitch_ = std::asin(std::clamp(camFwd_.y, -0.99f, 0.99f));
                hint(std::string("Photo Mode ON (WASD + Space / Ctrl, ") + keyName(gb[ACT_PHOTO_MODE]) + " to exit)", 3.0f);
            } else {
                hint("Photo Mode OFF", 1.5f);
            }
        }
        if (hot(ACT_SLOW_MO) && !hqOpen_) {
            slowMo_ = !slowMo_;
            hint(slowMo_ ? "Slow-Motion ON (0.28x)" : "Slow-Motion OFF", 2.0f);
        }
        {
            if (hot(ACT_CLEAN_VIEW) && !hqOpen_) {
                settings_.effects.cleanView = settings_.effects.cleanView ? 0 : 1;
                particles_.setEffects(settings_.effects);
                hint(settings_.effects.cleanView
                     ? std::string("Clean View ON (smoke, dust, fire, sparks hidden - ") + keyName(gb[ACT_CLEAN_VIEW]) + " restores)"
                     : std::string("Clean View OFF (effects restored)"), 2.5f);
            }
        }
        if (hot(ACT_HIDE_HUD)) {
            settings_.gameplay.hideHud = settings_.gameplay.hideHud ? 0 : 1;
        }
        {
            if (hot(ACT_STORM) && !hqOpen_ && sim_) {
                weather_.toggleStorm();
                tutSig_.stormToggles++;
                hint(weather_.out().manualStorm ? "Thunderstorm rolling in" : "Storm clearing", 2.5f);
            }
        }
        if (hot(ACT_RAIN) && !hqOpen_ && sim_) {   // rain: off -> light -> heavy
            float cur = weather_.out().rain;
            int nxt = (cur < 0.1f) ? 1 : (cur < 0.7f ? 2 : 0);
            weather_.forceRain(nxt);
            hint(nxt == 0 ? "Rain off" : (nxt == 1 ? "Light rain" : "Heavy rain"), 2.0f);
        }
        // Tsunami hotkey disabled per user request.
        if (hot(ACT_OBJECTIVES) && !hqOpen_ && !photoMode_) {   // fold / unfold the objectives panel
            settings_.gameplay.objectivesCollapsed = settings_.gameplay.objectivesCollapsed ? 0 : 1;
            tutSig_.objectivesToggles++;
            audio_->play2D(SND_UI_CLICK, 0.4f);
        }
        if (hot(ACT_TACTICAL_MAP) && !hqOpen_ && !photoMode_ && !flying) {
            mapOpen_ = !mapOpen_;
            if (mapOpen_) {
                Vec3 fp = focusPoint();
                mapCenterX_ = fp.x; mapCenterZ_ = fp.z;
                if (vehicles_.activeVehicle() && vehicles_.activeVehicle()->kind == VehicleKind::BM21Grad) mapMode_ = 0;
            }
            audio_->play2D(mapOpen_ ? SND_UI_CLICK : SND_UI_BACK, 0.7f);
        }
        if (hot(ACT_ICBM) && !hqOpen_ && !photoMode_ && !flying) {   // (B is the wheel brake in flight)
            if (!mapOpen_) {
                mapOpen_ = true; mapMode_ = 2;
                Vec3 fp = focusPoint();
                mapCenterX_ = fp.x; mapCenterZ_ = fp.z;
                audio_->play2D(SND_UI_CLICK, 0.7f);
            } else {
                handleIcbmKey();
            }
        }
        if (esc) {
            if (mapOpen_) { mapOpen_ = false; audio_->play2D(SND_UI_BACK); break; }
            muzzleFlashTimer_ = std::max(0.0f, muzzleFlashTimer_ - dt);
    rpgWarheadReload_ = std::max(0.0f, rpgWarheadReload_ - dt);
    if (hqOpen_ || mapOpen_) { hqOpen_ = false; audio_->play2D(SND_UI_BACK); break; }
            if (photoMode_) { photoMode_ = false; audio_->play2D(SND_UI_BACK); break; }
            setPaused(true); audio_->play2D(SND_UI_BACK); break;
        }
        if (autoSlowMoTimer_ > 0.0f) autoSlowMoTimer_ = std::max(0.0f, autoSlowMoTimer_ - dt);
        float simDt = dt;
        if (photoMode_) simDt = 0.0f;
        else if (slowMo_ || (autoSlowMoTimer_ > 0.0f && settings_.gameplay.autoSlowMo)) simDt = dt * 0.28f;
        updatePlaying(simDt, in);
        updateTutorial(dt);
        if (!cleanPhotoFrame && !settings_.gameplay.hideHud && !photoMode_) { drawHud(); drawTutorialHud(); }
        if (!cleanPhotoFrame && hqOpen_) drawHqTerminal();
        if (!cleanPhotoFrame && mapOpen_) drawTacticalMap();
        break;
    }
    case GameState::Paused:
        sim_->update(dt, focusPoint());
        if (esc) {
            if (settingsOpen_) { settingsOpen_ = false; }
            else setPaused(false);
            audio_->play2D(SND_UI_BACK);
            break;
        }
        drawHud();
        if (settingsOpen_) drawSettings();
        else drawPauseMenu();
        break;
    }
    if (photoShotPending_) {
        std::time_t now = std::time(nullptr);
        char name[96];
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &now);
#else
        localtime_r(&now, &tmv);
#endif
        std::strftime(name, sizeof(name), "screenshots/sink_photo_%Y%m%d_%H%M%S.bmp", &tmv);
        req_.screenshot = name;
        photoShotNotice_ = name;
        photoShotPending_ = false;
    } else {
        int shotKey = settings_.controls.bind[ACT_SCREENSHOT];
        if (shotKey > 0 && shotKey < Input::kKeys && in.pressed[shotKey] && !ui_.waitingForKey()) {
            photoShotPending_ = true;
        }
    }
    if (!photoShotPending_ && req_.screenshot.empty() && (state_ == GameState::Playing || state_ == GameState::Paused) && (overlay_ || settings_.debug.overlay || settings_.debug.structureView != 0)) drawDebugOverlay();
    ui_.end();
    uiSounds();
    if (sim_ && state_ != GameState::Loading && state_ != GameState::LoadFailed && !frame_.menuVideoBg) {
        updateWeather(dt);
        updateWaterFx(dt);
        if (sand_) {
            sand_->setBudget(64 + 64 * std::clamp(settings_.video.sandQuality, 0, 3));
            sand_->update(state_ == GameState::Playing ? focusPoint() : camPos_, dt, time_, settings_.gameplay.sandErosion != 0);
            if (scatterDirty_ && time_ - scatterSaved_ > 30.0) saveScatterState();
            if (time_ - waterSaved_ > 15.0 && sim_->waterSim().hasRenderableWater()) saveWaterState();
        }
        coastalDebris_.step(dt, (float)time_, state_ == GameState::Playing ? focusPoint() : camPos_, *sim_, sand_.get());
        updateLighting();
        updateAmbience(dt);
        buildFrame(state_ == GameState::Playing ? 1.0f : 1.0f);
    }
    req_.captureMouse = (state_ == GameState::Playing || state_ == GameState::Spawning) && in.focused && !hqOpen_ && !mapOpen_ && !av_.loadoutOpen;
    if (state_ == GameState::Dead) req_.captureMouse = false;
}

// Menu feedback: a call-to-action press gets the confirm cue, any other press the click, and moving the
// pointer onto a control or the keyboard / controller focus onto the next one a soft navigation tick.
// All of it goes through the UI bus, so the Interface volume and its mute apply (audio scenes decide when it is audible).
void Game::uiSounds() {
    if (ui_.primaryClickedThisFrame()) audio_->play2D(SND_UI_CONFIRM, 0.8f);
    else if (ui_.clickedThisFrame()) audio_->play2D(SND_UI_CLICK, 0.8f);
    else if (ui_.hoverChangedThisFrame()) audio_->play2D(ui_.keyboardFocusActive() ? SND_UI_NAV : SND_UI_HOVER, 0.25f);
}

void Game::updatePlaying(float dt, Input& in) {
    const auto& b = settings_.controls.bind;
    auto down = [&](int a) { int k = b[a]; return k > 0 && k < Input::kKeys && in.down[k]; };
    auto pressed = [&](int a) { int k = b[a]; return k > 0 && k < Input::kKeys && in.pressed[k]; };
    campaign_.update(dt > 0.0f ? dt : lastDt_);
    if (objBannerTimer_ > 0.0f) objBannerTimer_ = std::max(0.0f, objBannerTimer_ - (dt > 0.0f ? dt : lastDt_));
    objectives_.update(dt > 0.0f ? dt : lastDt_, focusPoint(), health_ > 0.0f);
    processObjectiveEvents();
    vehicles_.syncTrafficCap(settings_.video.preset, settings_.gameplay.ambientTraffic != 0, sim_.get(), focusPoint());
    // Photo mode free camera
    if (photoMode_) {
        float sens = 0.0022f * settings_.controls.sensitivity / 50.0f;
        freeCamYaw_ -= in.mouseDX * sens;
        freeCamPitch_ = std::clamp(freeCamPitch_ + (settings_.controls.invertY ? 1.0f : -1.0f) * in.mouseDY * sens, -1.52f, 1.52f);
        camFwd_ = Vec3(-std::sin(freeCamYaw_) * std::cos(freeCamPitch_), std::sin(freeCamPitch_), -std::cos(freeCamYaw_) * std::cos(freeCamPitch_));
        Vec3 right = normalize(cross(camFwd_, Vec3(0, 1, 0)));
        camUp_ = normalize(cross(right, camFwd_));
        float spd = (down(ACT_SPRINT) ? 45.0f : 14.0f) * lastDt_;
        if (down(ACT_FORWARD)) freeCamPos_ = freeCamPos_ + camFwd_ * spd;
        if (down(ACT_BACK)) freeCamPos_ = freeCamPos_ - camFwd_ * spd;
        if (down(ACT_RIGHT)) freeCamPos_ = freeCamPos_ + right * spd;
        if (down(ACT_LEFT)) freeCamPos_ = freeCamPos_ - right * spd;
        if (down(ACT_JUMP)) freeCamPos_.y += spd;
        if (down(ACT_CROUCH)) freeCamPos_.y -= spd;
        camPos_ = freeCamPos_;
        return;
    }
    if (hqOpen_) {
        pin_ = PlayerInput();
        vin_ = VehicleInput();
        sim_->update(dt, focusPoint());
        particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
        routeFx();
        return;
    }
    // Driving a ground/water vehicle
    if (portEntities_.isOccupied()) {
        float sens = 0.0022f * settings_.controls.sensitivity / 50.0f;
        float fovScale = settings_.video.fov / 70.0f;
        player_.look(-in.mouseDX * sens * fovScale, (settings_.controls.invertY ? 1.0f : -1.0f) * in.mouseDY * sens * fovScale);
        if (pressed(ACT_ENTER_EXIT)) {
            Vec3 exitPos;
            std::string exitMsg;
            if (portEntities_.toggleEnterExit(player_.feet(), scripts_.get(), exitPos, exitMsg)) {
                player_.teleport(exitPos);
                hint(exitMsg, 2.0f);
            }
            return;
        }
        float throttle = (down(ACT_FORWARD) ? 1.0f : 0.0f) - (down(ACT_BACK) ? 1.0f : 0.0f);
        float steer = (down(ACT_LEFT) ? 1.0f : 0.0f) - (down(ACT_RIGHT) ? 1.0f : 0.0f);
        std::string notice;
        bool forceExit = false;
        Vec3 forceExitPos;
        portEntities_.setSeaLevel(sim_->data().terrain.seaLevel);
        portEntities_.step(dt, throttle, steer, pressed(ACT_JUMP), in.down[1], in.down[2],
                           sim_->data(), props_, sim_->physics(), sim_->terrain(), scripts_.get(), notice, forceExit, forceExitPos,
                           [this](const Vec3& hitPos, const Vec3& moveDir, const Vec3& rightVec, float halfW, float impactSpeed, bool isWorldVoxel) -> float {
                               if (audio_) audio_->play(SND_IMPACT_HEAVY, hitPos, std::min(1.4f, 0.30f + impactSpeed * 0.06f), 0.80f, SndCat::Effects, 18.0f);
                               shake(std::min(0.35f, impactSpeed * 0.022f));
                               if (sim_ && isWorldVoxel && impactSpeed >= 2.5f) {
                                   int removed = 0;
                                   const float momentum = impactSpeed * 16.5f;  // heavy Teardown truck/forklift momentum (snaps poles & walls!)
                                   return sim_->destruction().vehicleRam(hitPos, moveDir, rightVec, halfW * 0.95f, 2.4f, momentum, removed);
                               }
                               return 0.0f;
                           },
                           [this](uint32_t propIndex, const Vec3& hitPos, const Vec3& moveDir, float impactSpeed) -> float {
                               if (!sim_ || propIndex >= sim_->data().props.size()) return -1.0f;
                               const auto& p = sim_->data().props[propIndex];
                               if (p.templateId >= sim_->data().propTemplates.size()) return -1.0f;
                               const auto& t = sim_->data().propTemplates[p.templateId];
                               const float volM3 = std::max(0.5f, (float)t.sx * (float)t.sy * (float)t.sz * t.voxelSize * t.voxelSize * t.voxelSize);
                               const float keepFrac = std::clamp(1.0f - (volM3 / 85.0f), 0.32f, 0.88f);
                               const float pushSpeed = impactSpeed * (0.45f + 0.50f * keepFrac);
                               const Vec3 vel = moveDir * pushSpeed + Vec3(0.0f, std::min(3.5f, impactSpeed * 0.18f), 0.0f);
                               const Vec3 spinAxis(-moveDir.z, 0.35f, moveDir.x);
                               const Vec3 angVel = spinAxis * std::clamp(impactSpeed * 0.18f * (1.0f - keepFrac + 0.3f), 0.25f, 3.2f);
                               if (uint32_t bodyId = props_.convert(propIndex, sim_->destruction(), sim_->physics(), vel, angVel); bodyId != 0) {
                                   // Instant directional voxel tunnel carved along impact direction (shaped to hit vector, zero stall!)
                                   const float dentRadius = std::clamp(0.55f + impactSpeed * 0.07f, 0.60f, 1.35f);
                                   const float dentPower  = std::clamp(1.15f + impactSpeed * 0.12f, 1.20f, 2.40f);
                                   sim_->destruction().damageBody(bodyId, hitPos, dentRadius, dentPower);
                                   sim_->destruction().damageBody(bodyId, hitPos + moveDir * 0.45f, dentRadius * 0.90f, dentPower * 0.95f);
                                   if (impactSpeed >= 4.0f) {
                                       sim_->destruction().damageBody(bodyId, hitPos + moveDir * 0.95f, dentRadius * 0.78f, dentPower * 0.85f);
                                   }
                                   if (audio_) audio_->play(SND_IMPACT_HEAVY, hitPos, std::min(1.5f, 0.4f + impactSpeed * 0.07f), 0.78f, SndCat::Effects, 20.0f);
                                   shake(std::min(0.40f, impactSpeed * 0.025f));
                                   return keepFrac;
                               }
                               return -1.0f;
                           });
        if (!notice.empty()) hint(notice, 2.8f);
        if (forceExit) {
            player_.teleport(forceExitPos);
            return;
        }
        Vec3 lookDir = player_.forward();
        Vec3 chasePos, chaseTgt;
        if (portEntities_.getChaseCamera(lookDir, chasePos, chaseTgt)) {
            camPos_ = chasePos;
            camFwd_ = normalize(chaseTgt - chasePos);
            player_.teleport(chaseTgt);
        }
        // Keep world chunks, props, colliders, and particles streaming normally while driving far away!
        sim_->update(dt, chaseTgt);
        props_.update(chaseTgt, sim_->physics());
        interiors_.update(chaseTgt, dt, sim_->voxels(), sim_->destruction(), sim_->physics(), settings_);
        particles_.update(dt, Vec3(1.5f, 0, 0.5f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
        routeFx();
        return;
    }
    if (vehicles_.occupiedIndex() >= 0) {
        if (pressed(ACT_TIME_OF_DAY)) {
            settings_.gameplay.timeOfDay = (settings_.gameplay.timeOfDay + 1) % 4;
            static const char* n[] = {"Noon", "Golden hour", "Sunset", "Night"};
            hint(std::string("Time of day: ") + n[settings_.gameplay.timeOfDay]);
        }
        if (pressed(ACT_DEBUG_OVERLAY)) { overlay_ = !overlay_; tutSig_.overlayToggles++; }
        if (pressed(ACT_ENTER_EXIT)) {
            Vec3 exitPos;
            if (vehicles_.exit(exitPos)) {
                player_.teleport(exitPos);
                hint("Exited vehicle.", 1.5f);
                return;
            }
        }
        float sens = 0.0022f * settings_.controls.sensitivity / 50.0f;
        player_.look(-in.mouseDX * sens, (settings_.controls.invertY ? 1.0f : -1.0f) * in.mouseDY * sens);
        vin_.throttle = (down(ACT_FORWARD) ? 1.0f : 0.0f) - (down(ACT_BACK) ? 1.0f : 0.0f);
        vin_.steer = (down(ACT_RIGHT) ? 1.0f : 0.0f) - (down(ACT_LEFT) ? 1.0f : 0.0f);
        vin_.turbo = down(ACT_SPRINT);
        vin_.handbrake = down(ACT_JUMP);
        vin_.firePressed = !ui_.mouseOverUi() && pressed(ACT_FIRE);
        vin_.fire = !ui_.mouseOverUi() && down(ACT_FIRE);
        vin_.stopSalvo = pressed(ACT_JUMP);
        vin_.reload = pressed(ACT_RELOAD);
        vin_.cycleFireMode = pressed(ACT_VEH_FIRE_MODE) || (!ui_.mouseOverUi() && pressed(ACT_ALT_FIRE));
        vin_.aimYaw = player_.yaw();
        vin_.aimPitch = std::clamp(player_.pitch() + 0.25f, 0.02f, 0.96f);
        // aim keys (arrows by default) give fine ballistic azimuth / elevation adjustments
        vin_.manualYawDelta = ((down(ACT_AIM_LEFT) ? 1.0f : 0.0f) - (down(ACT_AIM_RIGHT) ? 1.0f : 0.0f)) * 0.9f * dt;
        vin_.manualPitchDelta = ((down(ACT_AIM_UP) ? 1.0f : 0.0f) - (down(ACT_AIM_DOWN) ? 1.0f : 0.0f)) * 0.45f * dt;
        pin_ = PlayerInput();
        Vec3 focus = focusPoint();
        sim_->update(dt, focus);
        props_.update(focus, sim_->physics());
        interiors_.update(focus, dt, sim_->voxels(), sim_->destruction(), sim_->physics(), settings_);
        particles_.setTeardownMode(settings_.video.teardownVfx != 0);
        particles_.setLimit(settings_.video.teardownVfx ? 24000 : std::clamp(settings_.video.debrisLimit * 6, 1500, 30000));
        particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
        routeFx();
        updateHealth(dt);
        if (state_ != GameState::Playing) return;
        for (auto& h : hints_) h.second -= dt;
        hints_.erase(std::remove_if(hints_.begin(), hints_.end(), [](const auto& h) { return h.second <= 0; }), hints_.end());
        if (const Vehicle* v = vehicles_.activeVehicle()) {
            player_.teleport(v->pos + Vec3(0, 1.2f, 0));
            float cy = player_.yaw(), cp = std::clamp(player_.pitch(), -0.45f, 0.75f);
            Vec3 lookDir(-std::sin(cy) * std::cos(cp), std::sin(cp), -std::cos(cy) * std::cos(cp));
            float dist = (v->kind == VehicleKind::BM21Grad || v->kind == VehicleKind::PoliceBoat) ? 11.0f : 7.5f;
            camPos_ = v->pos + Vec3(0, 2.8f, 0) - lookDir * dist;
            float gy = sim_->terrain().height(camPos_.x, camPos_.z);
            if (camPos_.y < gy + 0.8f) camPos_.y = gy + 0.8f;
            camFwd_ = normalize((v->pos + Vec3(0, 1.8f, 0)) - camPos_);
            Vec3 r = normalize(cross(camFwd_, Vec3(0, 1, 0)));
            camUp_ = normalize(cross(r, camFwd_));
        }
        return;
    }
    if (myPlane_ >= 0) {
        // ---- flying: the aircraft takes the controls
        if (pressed(ACT_TIME_OF_DAY)) {
            settings_.gameplay.timeOfDay = (settings_.gameplay.timeOfDay + 1) % 4;
            static const char* n[] = {"Noon", "Golden hour", "Sunset", "Night"};
            hint(std::string("Time of day: ") + n[settings_.gameplay.timeOfDay]);
        }
        if (pressed(ACT_DEBUG_OVERLAY)) { overlay_ = !overlay_; tutSig_.overlayToggles++; }
        pin_ = PlayerInput();
        updateFlightInput(dt, in);
        Vec3 focus = focusPoint();
        sim_->update(dt, focus);
        props_.update(focus, sim_->physics());
        interiors_.update(focus, dt, sim_->voxels(), sim_->destruction(), sim_->physics(), settings_);
        particles_.setTeardownMode(settings_.video.teardownVfx != 0);
        particles_.setLimit(settings_.video.teardownVfx ? 24000 : std::clamp(settings_.video.debrisLimit * 6, 1500, 30000));
        particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
        routeFx();
        updateHealth(dt);
        if (state_ != GameState::Playing) return;
        for (auto& h : hints_) h.second -= dt;
        hints_.erase(std::remove_if(hints_.begin(), hints_.end(), [](const auto& h) { return h.second <= 0; }), hints_.end());
        if (myPlane_ >= 0) updateAircraftCamera(dt);
        else updateCamera(dt);
        aircraftAudio(dt);
        return;
    }
    // on foot: F climbs into the nearest aircraft within reach
    if (pressed(ACT_ENTER_EXIT)) {
        int best = -1;
        float bestD = 1e9f;
        for (size_t i = 0; i < planes_.size(); ++i) {
            const Plane& pl = planes_[i];
            if (pl.wreck) continue;
            float reach = acParts_[pl.type].radius * 0.45f + 3.0f;
            Vec3 cockpit = pl.fm.worldPoint(acDefs_[pl.type].eye);
            float dd = std::min(length(pl.fm.pos - player_.feet()), length(cockpit - player_.eye()));
            if (dd < reach && dd < bestD) { bestD = dd; best = (int)i; }
        }
        int bestVeh = vehicles_.findNearestEnterable(player_.feet(), 6.5f);
        float vehD = (bestVeh >= 0) ? length(vehicles_.vehicles()[bestVeh].pos - player_.feet()) : 1e9f;
        if (bestVeh >= 0 && (best < 0 || vehD < bestD)) {
            const Vehicle& v = vehicles_.vehicles()[bestVeh];
            if (v.kind == VehicleKind::BM21Grad && !campaign_.canUseBm21()) {
                hint("BM-21 Grad locked in Company mode. Unlock at HQ [" + keyOf(ACT_HQ) + "] ($4500).", 3.5f);
                return;
            }
            if (vehicles_.enter(bestVeh)) {
                hint(std::string("Entered ") + VehicleSystem::kindName(v.kind) +
                     (v.kind == VehicleKind::BM21Grad ? " (LMB: Salvo, R: Reload, F: Exit)" : " (WASD: Drive, Shift: Turbo, F: Exit)"), 3.5f);
                return;
            }
        }
        if (best >= 0) { enterPlane(best); return; }
        Vec3 pePos;
        std::string peMsg;
        if (portEntities_.toggleEnterExit(player_.feet(), scripts_.get(), pePos, peMsg)) {
            player_.teleport(pePos);
            hint(peMsg, 3.0f);
            return;
        }
        hint("No aircraft or vehicle in reach.", 1.5f);
    }
    // look
    float sens = 0.0022f * settings_.controls.sensitivity / 50.0f;
    float fovScale = settings_.video.fov / 70.0f;
    player_.look(-in.mouseDX * sens * fovScale, (settings_.controls.invertY ? 1.0f : -1.0f) * in.mouseDY * sens * fovScale);
    // tools
    Tool prev = tool_;
    for (int i = 0; i < 6; ++i)
        if (pressed(ACT_TOOL1 + i)) tool_ = (Tool)i;
    if (pressed(ACT_TOOL7)) tool_ = Tool::Hose;
    if (pressed(ACT_TOOL8)) tool_ = Tool::Extinguisher;
    if (pressed(ACT_NEXT_TOOL)) tool_ = (Tool)(((int)tool_ + 1) % (int)Tool::Count);
    if (pressed(ACT_PREV_TOOL)) tool_ = (Tool)(((int)tool_ + (int)Tool::Count - 1) % (int)Tool::Count);
    if (tool_ != prev) { toolSwitchTime_ = 1.6f; audio_->play2D(SND_UI_HOVER, 0.6f, 0.8f); }
    if (pressed(ACT_FLY)) {
        player_.setFly(!player_.flying());
        tutSig_.flyToggles++;
        hint(player_.flying() ? "Fly mode: Space up, Ctrl down, Shift fast." : "Walking.");
    }
    if (pressed(ACT_TIME_OF_DAY)) {
        settings_.gameplay.timeOfDay = (settings_.gameplay.timeOfDay + 1) % 4;
        static const char* n[] = {"Noon", "Golden hour", "Sunset", "Night"};
        hint(std::string("Time of day: ") + n[settings_.gameplay.timeOfDay]);
    }
    if (pressed(ACT_DEBUG_OVERLAY)) { overlay_ = !overlay_; tutSig_.overlayToggles++; }
    // [E], or the X button of a game controller (on foot), uses what the prompt shows
    // (the controller's X only when the prompt shows something: on foot it had no other job, and it must not fall through to
    // [E]'s old "clear charges" behaviour)
    if (pressed(ACT_INTERACT) || (in.pad.connected && (in.pad.pressed & 0x4000) && myPlane_ < 0 && prompt_.kind != 0)) {
        std::string intMsg;
        if (useMechanism()) {
            // a door, the elevator: done (useMechanism shows its own message)
        } else if (buildingEntities_.interact(player_.eye(), camFwd_, scripts_.get(), intMsg)) {
            hint(intMsg);
        } else if (interiors_.interact(player_.eye(), camFwd_, sim_->destruction(), sim_->physics(), intMsg)) {
            hint(intMsg);
        } else {
            charges_.clear();
            clearBalls();
            hint("Cleared charges and wrecking balls.");
        }
    }
    if (pressed(ACT_RELOAD)) {
        if (tool_ == Tool::Rifle && rifleMag_ < 30 && reload_ <= 0) { reload_ = 1.8f; tutSig_.reloads++; audio_->play2D(SND_RELOAD, 0.7f); }
        if (tool_ == Tool::Rocket && rockets_left_ < 4 && reload_ <= 0) { reload_ = 2.5f; audio_->play2D(SND_RELOAD, 0.7f, 0.8f); }
    }
    if (pressed(ACT_DETONATE)) detonate();
    pin_.forward = (down(ACT_FORWARD) ? 1.0f : 0.0f) - (down(ACT_BACK) ? 1.0f : 0.0f);
    pin_.right = (down(ACT_RIGHT) ? 1.0f : 0.0f) - (down(ACT_LEFT) ? 1.0f : 0.0f);
    pin_.jump = down(ACT_JUMP);
    pin_.sprint = down(ACT_SPRINT);
    pin_.crouch = down(ACT_CROUCH);
    if (!ui_.mouseOverUi()) {
        if (pressed(ACT_FIRE)) useTool(true, false, dt);
        else if (down(ACT_FIRE)) useTool(true, true, dt);
        if (pressed(ACT_ALT_FIRE)) useTool(false, false, dt);
    }
    cooldown_ = std::max(0.0f, cooldown_ - dt);
    if (reload_ > 0) {
        reload_ -= dt;
        if (reload_ <= 0) {
            if (tool_ == Tool::Rifle) rifleMag_ = 30;
            else rockets_left_ = 4;
        }
    }
    toolSwitchTime_ = std::max(0.0f, toolSwitchTime_ - dt);
    // simulation
    float interp = sim_->update(dt, player_.eye());
    (void)interp;
    props_.update(player_.feet(), sim_->physics());
    interiors_.update(player_.feet(), dt, sim_->voxels(), sim_->destruction(), sim_->physics(), settings_);
    updateMechanisms(dt);
    particles_.setTeardownMode(settings_.video.teardownVfx != 0);
    particles_.setLimit(settings_.video.teardownVfx ? 24000 : std::clamp(settings_.video.debrisLimit * 6, 1500, 30000));
    if (sim_) {
        for (const Vehicle& v : vehicles_.vehicles()) {
            if (length2(v.vel) > 0.25f) {
                sim_->smoke().pushMovingBody(v.pos + Vec3(0, 1.1f, 0), v.vel, 2.4f);
                particles_.pushParticlesByBody(v.pos + Vec3(0, 1.1f, 0), v.vel, 2.6f, dt);
            }
        }
        for (const auto& kv : sim_->destruction().bodies()) {
            const VoxelBody& b = *kv.second;
            if (!b.active || length2(b.vel) < 0.25f) continue;
            Vec3 wp = b.toWorld(b.mass.com);
            float r = std::max(1.2f, 0.5f * std::max({b.grid.sx, b.grid.sy, b.grid.sz}) * b.grid.vs + 0.8f);
            particles_.pushParticlesByBody(wp, b.vel, r, dt);
        }
    }
    particles_.update(dt, Vec3(3.2f, 0, 0.9f), sim_ ? &sim_->smoke() : nullptr, sim_ ? &sim_->voxels() : nullptr, sim_ ? &sim_->terrain() : nullptr);
    routeFx();
    // footsteps, landing, damage
    int steps = player_.takeSteps();
    for (int i = 0; i < steps; ++i) {
        audio_->play((Snd)(SND_STEP1 + rng_.next() % 3), player_.feet(), player_.swimming() ? 0.0f : 0.35f, rng_.range(0.9f, 1.1f));
        // footprints pressed into the sand (left / right alternating), shells and pebbles react
        Vec3 f = player_.feet();
        if (!player_.flying() && !player_.swimming() && f.y - sim_->terrain().height(f.x, f.z) < 0.3f) {
            leftFoot_ = !leftFoot_;
            Vec3 fw = player_.flatForward();
            float speed = std::hypot(player_.velocity().x, player_.velocity().z);
            sand_->footprint(f.x, f.z, fw.x, fw.z, leftFoot_, 80.0f, speed, 0.0f);
            Vec3 side = player_.right() * (leftFoot_ ? -0.095f : 0.095f);
            pressScatter(f.x + side.x, f.z + side.z, fw.x, fw.z, 0.16f, speed > 4.0f);
            coastalDebris_.onFootstep(f.x + side.x, f.z + side.z, fw.x, fw.z, speed);
        }
    }
    updateHealth(dt);
    if (state_ != GameState::Playing) return;
    aircraftAudio(dt);
    // hints decay
    for (auto& h : hints_) h.second -= dt;
    hints_.erase(std::remove_if(hints_.begin(), hints_.end(), [](const auto& h) { return h.second <= 0; }), hints_.end());
    updateCamera(dt);
}

void Game::fixedStep(float dt) {
    bool settling = state_ == GameState::Spawning && spawnPhase_ == 1;
    if (state_ != GameState::Playing && !settling) {
        if (state_ == GameState::Dead) { updateRockets(dt); updateBall(dt); updateCharges(dt); fixedStepAircraft(dt); }
        return;
    }
    if (settling) {
        PlayerInput none;
        player_.fixedUpdate(dt, none, sim_->physics(), sim_->terrain(), sim_->data().terrain.seaLevel);
        return;
    }
    if (myPlane_ < 0 && vehicles_.occupiedIndex() < 0 && !portEntities_.isOccupied()) {
        // flood / tsunami water at the player (the hose's 3D water counts as wading depth too)
        const WaterSim& ws = sim_->waterSim();
        Vec3 f = player_.feet();
        float d = ws.depthAt(f.x, f.z);
        float ground = sim_->terrain().height(f.x, f.z);
        bool flood = d > 0.05f && ws.surfaceYAt(f.x, f.z) > f.y - 0.3f && ground > sim_->data().terrain.seaLevel - 0.3f;
        player_.setFlood(flood ? ws.surfaceYAt(f.x, f.z) : -1e9f, flood ? ws.surfaceYAt(f.x, f.z) - f.y : 0.0f,
                         flood ? ws.velocityAt(f.x, f.z) : Vec2(0, 0));
        player_.fixedUpdate(dt, pin_, sim_->physics(), sim_->terrain(), sim_->data().terrain.seaLevel);
    }
    fixedStepMechanisms(dt);
    if (buildingEntities_.active()) buildingEntities_.step(dt, player_.feet(), sim_->physics(), scripts_.get());
    fixedStepAircraft(dt);
    vehicles_.step(dt, vin_, sim_.get(), sand_.get(), &particles_, Vec3(1.5f, 0, 0.5f),
                   campaign_.vehiclePowerMult(), (float)settings_.gameplay.bm21ReloadSec,
                   [this](const Vec3& p, float r, float pw) { explodeAt(p, r, pw); },
                   [this]() { campaign_.onConvoyDestroyed(); hint("Hostile convoy vehicle destroyed!", 2.5f); },
                   [this](const Vec3& p) { triggerIcbmImpact(p); },
                   [this](const Vec3& p) {
                       audio_->play(SND_GRAD_LAUNCH, p, 1.35f, rng_.range(0.88f, 1.06f), SndCat::Effects, 40.0f);
                       shake(0.22f);
                   });
    bots_.step(dt, player_.feet(), myPlane_ >= 0 || vehicles_.occupiedIndex() >= 0 || portEntities_.isOccupied(),
               settings_.gameplay.difficulty, settings_.video.preset, sim_.get(),
               [this](float dmg, const char* cause) { if (!settings_.debug.godMode) { health_ = std::max(0.0f, health_ - dmg); regenDelay_ = 4.0f; hurtFlash_ = 0.7f; if (health_ <= 0.0f && state_ == GameState::Playing) { deathCause_ = cause; state_ = GameState::Dead; deathTimer_ = 0.0f; ++deaths_; } } },
               [this]() { campaign_.onHostageRescued(); hint("Hostage rescued!", 2.5f); }, &interiors_);
    if (state_ != GameState::Playing) return;
    updateRockets(dt);
    updateBall(dt);
    updateCharges(dt);
}

// ----------------------------------------------------------------- camera --

void Game::updateCamera(float dt) {
    if (trailerCamOn_) { camPos_ = trailerCamPos_; camFwd_ = trailerCamFwd_; camUp_ = trailerCamUp_; return; }
    trauma_ = std::max(0.0f, trauma_ - dt * 0.9f);
    if (rumbleLeft_ > 0) {
        rumbleLeft_ = std::max(0.0f, rumbleLeft_ - dt);
        trauma_ = std::max(trauma_, std::min(1.0f, rumbleAmp_ * std::sqrt(rumbleLeft_ / rumbleDur_) * settings_.gameplay.cameraShake / 100.0f));
    }
    flash_ = std::max(0.0f, flash_ - dt * 3.0f);
    recoil_ *= std::exp(-dt * 12.0f);
    fovPunch_ *= std::exp(-dt * 6.0f);
    landDip_ *= std::exp(-dt * 9.0f);
    shakeTime_ += dt;
    float t2 = trauma_ * trauma_;
    auto n = [&](float f, float o) { return std::sin(shakeTime_ * f + o) * 0.6f + std::sin(shakeTime_ * f * 2.3f + o * 1.7f) * 0.4f; };
    float yawS = t2 * 0.05f * n(23.0f, 1.0f), pitchS = t2 * 0.05f * n(27.0f, 4.0f), rollS = t2 * 0.06f * n(19.0f, 7.0f);
    Vec3 eye = player_.eye();
    if (settings_.gameplay.headBob && player_.onGround()) {
        float hs = std::hypot(player_.velocity().x, player_.velocity().z);
        float k = std::min(1.0f, hs / 6.0f);
        eye = eye + Vec3(0, std::sin(player_.bobPhase() * 2.0f) * 0.035f * k, 0) + player_.right() * (std::sin(player_.bobPhase()) * 0.025f * k);
    }
    eye.y -= landDip_;
    float yaw = player_.yaw() + yawS, pitch = std::clamp(player_.pitch() + pitchS + recoil_, -1.55f, 1.55f);
    camFwd_ = Vec3(-std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
    Vec3 right = normalize(cross(camFwd_, Vec3(0, 1, 0)));
    Vec3 up = normalize(cross(right, camFwd_));
    camUp_ = normalize(up * std::cos(rollS) + right * std::sin(rollS));
    camPos_ = eye;
}

// Sun and moon positions from the time of day; the sun's colour at the ground
// from the same Rayleigh/Mie atmosphere the sky shader integrates.
static Vec3 sunTransmittance(float elevation) {
    const Vec3 tauR(0.0464f, 0.108f, 0.2648f);   // Rayleigh optical depth at the zenith (sea level)
    const float tauM = 0.0277f;                    // Mie
    float elDeg = elevation / kDeg2Rad;
    if (elDeg < -2.0f) return Vec3(0, 0, 0);
    float m = 1.0f / (std::sin(std::max(elevation, -0.035f)) + 0.50572f * std::pow(std::max(elDeg + 6.07995f, 0.01f), -1.6364f));
    m = std::min(m, 40.0f);
    Vec3 t(std::exp(-(tauR.x + tauM) * m), std::exp(-(tauR.y + tauM) * m), std::exp(-(tauR.z + tauM) * m));
    float fade = std::clamp((elDeg + 2.0f) / 3.0f, 0.0f, 1.0f);
    return t * fade;
}

void Game::updateLighting() {
    SceneLighting& L = frame_.light;
    static const float presetHours[4] = {12.5f, 17.4f, 18.6f, 23.5f};
    int tod = std::clamp(settings_.gameplay.timeOfDay, 0, 3);
    if (tod != lastTodPreset_) { hours_ = presetHours[tod]; lastTodPreset_ = tod; }
    if (settings_.gameplay.dayCycle && state_ != GameState::Paused) hours_ = std::fmod(hours_ + frame_.dt * 24.0f / (24.0f * 60.0f), 24.0f);
    // sun path: rises in the east (+x), culminates in the south (+z), sets in the west
    float ang = (hours_ - 6.0f) / 24.0f * 2.0f * kPi;
    const float tilt = 32.0f * kDeg2Rad;
    Vec3 sun = normalize(Vec3(std::cos(ang), std::sin(ang) * std::cos(tilt), std::sin(ang) * std::sin(tilt) + 0.08f));
    float mang = ang + kPi + 0.35f;
    Vec3 moon = normalize(Vec3(std::cos(mang), std::sin(mang) * std::cos(tilt - 0.1f), std::sin(mang) * std::sin(tilt) - 0.05f));
    float sunEl = std::asin(std::clamp(sun.y, -1.0f, 1.0f)), moonEl = std::asin(std::clamp(moon.y, -1.0f, 1.0f));
    Vec3 sunT = sunTransmittance(sunEl), moonT = sunTransmittance(moonEl);
    float night = 1.0f - std::clamp((sunEl / kDeg2Rad + 6.0f) / 8.0f, 0.0f, 1.0f);
    L.trueSunDir = sun;
    L.moonDir = moon;
    L.moonPhase = 0.7f;
    L.night = night;
    L.sunIntensity = 22.0f;
    L.moonIntensity = 22.0f * 0.0025f;
    L.hours = hours_;
    // the dominant light: sun by day, moon by night (cool, soft, directional, casts shadows).
    // Below the horizon the sun fades to zero before the shadow caster switches to the moon.
    if (sunEl > -0.02f) {
        L.sunDir = sun;
        L.sunColor = sunT * 3.4f * std::clamp((sunEl + 0.02f) / 0.05f, 0.0f, 1.0f);
    } else {
        L.sunDir = moon.y > 0.05f ? moon : normalize(Vec3(moon.x, 0.05f, moon.z));
        float up = std::clamp(moonEl / (12.0f * kDeg2Rad), 0.0f, 1.0f) * std::clamp((-sunEl - 0.02f) / 0.08f, 0.0f, 1.0f);
        Vec3 moonTint = Vec3(0.58f, 0.68f, 0.96f) * (0.6f + 0.4f * moonT.y);
        L.sunColor = moonTint * 0.105f * up;
    }
    // Night ambient: moonlight + sky glow so waves, shoreline and terrain stay readable in night storms
    L.ambientSky = Vec3(0.32f, 0.42f, 0.58f) * (1.0f - night) + Vec3(0.015f, 0.020f, 0.034f) * night;
    L.ambientGround = Vec3(0.22f, 0.2f, 0.17f) * (1.0f - night) * std::max(0.25f, sunT.y) + Vec3(0.007f, 0.0085f, 0.013f);
    L.exposureKey = 0.22f + (0.08f - 0.22f) * night;
    L.exposureMax = 6.0f + (2.5f - 6.0f) * night;
    L.exposureMin = 0.35f;
    L.skyZenith = Vec3(0.18f, 0.38f, 0.82f) * (1.0f - night);
    L.skyHorizon = Vec3(0.62f, 0.76f, 0.95f) * (1.0f - night);
    L.fogColor = Vec3(0.66f, 0.76f, 0.9f) * (1.0f - night);
    L.fogDensity = 0.0009f + 0.0006f * (1.0f - std::clamp(sunEl / (20.0f * kDeg2Rad), 0.0f, 1.0f));
    static const float coverage[4] = {0.18f, 0.42f, 0.6f, 0.82f};
    L.cloudCoverage = coverage[std::clamp(settings_.gameplay.weather, 0, 3)];
    L.exposure = 0.6f + 0.8f * settings_.video.brightness / 100.0f;   // manual bias on top of auto exposure
    L.cloudScale = 1.7f;
    float windT = (float)time_ * 0.004f;
    L.windX = 8.0f + 3.0f * std::sin(windT);
    L.windZ = 3.0f + 2.5f * std::cos(windT * 0.7f);
    if (sim_) sim_->setWind(Vec3(L.windX * 0.40f, 0.0f, L.windZ * 0.30f));
    applyWeatherLighting(L);
}

// ---------------------------------------------------------------- FX bus --

static uint32_t classColor(int soundClass) {
    switch (soundClass) {
    case 0: return rgba(0.62f, 0.6f, 0.57f, 1);   // concrete
    case 1: return rgba(0.6f, 0.42f, 0.33f, 1);   // brick
    case 2: return rgba(0.8f, 0.85f, 0.9f, 1);    // glass
    case 3: return rgba(0.4f, 0.4f, 0.42f, 1);    // metal
    case 4: return rgba(0.5f, 0.38f, 0.25f, 1);   // wood
    default: return rgba(0.75f, 0.72f, 0.65f, 1); // plaster / soft
    }
}

void Game::routeFx() {
    if (!sim_) return;
    Destruction& D = sim_->destruction();
    const Vec3 lp = camPos_;
    int breakSounds = 0;
    for (const FxEvent& e : D.fx()) {
        float dist = length(e.pos - lp);
        switch (e.type) {
        case FxType::Explosion: {
            particles_.explosion(e.pos, e.size);
            if (doors_) doors_->onExplosion(e.pos, e.size, 1.0f + 0.25f * e.size);
            if (buildingEntities_.active()) buildingEntities_.onExplosion(e.pos, e.size, sim_->physics());
            Snd s = e.size < 2.0f ? SND_EXPLOSION_SMALL : (e.size < 3.5f ? SND_EXPLOSION_MEDIUM : SND_EXPLOSION_LARGE);
            audio_->play(s, e.pos, 1.0f + e.size * 0.15f, rng_.range(0.9f, 1.05f), SndCat::Effects, 20.0f + e.size * 6.0f);
            if (dist > 220.0f) audio_->play(SND_DISTANT_BOOM, e.pos, 0.8f, rng_.range(0.9f, 1.1f), SndCat::Effects, 200.0f);
            shake(std::clamp(e.size * 9.0f / (dist + 6.0f), 0.0f, 0.9f));
            if (dist < e.size * 7.0f) flash_ = std::max(flash_, 0.55f * (1.0f - dist / (e.size * 7.0f)));
            fovPunch_ += std::clamp(e.size * 3.0f / (dist + 4.0f), 0.0f, 6.0f);
            Vec3 d = player_.eye() - e.pos;
            float pd = length(d);
            if (state_ == GameState::Playing && pd < e.size * 3.2f && !settings_.debug.godMode) {
                float k = 1.0f - pd / (e.size * 3.2f);
                player_.addVelocity(normalize(d + Vec3(0, 0.6f, 0)) * (14.0f * k));
                damage(110.0f * k * k * std::min(2.5f, e.size / 2.5f), "Caught in an explosion");
            }
            break;
        }
        case FxType::Break:
            particles_.materialDust(e.pos, e.material, (float)e.count * VS * VS * VS, false, classColor(e.material));
            if (breakSounds < 6) {
                ++breakSounds;
                Snd s = SND_SOFT;
                switch (e.material) {
                case 0: s = (rng_.next() & 1) ? SND_BREAK_CONCRETE : SND_BREAK_CONCRETE2; break;
                case 1: s = SND_BREAK_BRICK; break;
                case 3: s = (rng_.next() & 1) ? SND_METAL1 : SND_METAL2; break;
                case 4: s = (rng_.next() & 1) ? SND_WOOD1 : SND_WOOD2; break;
                default: s = SND_SOFT; break;
                }
                float vol = std::min(1.3f, 0.3f + std::log10(1.0f + e.count) * 0.35f);
                audio_->play(s, e.pos, vol, rng_.range(0.85f, 1.15f), SndCat::Effects, 8.0f);
            }
            break;
        case FxType::GlassShatter:
            particles_.materialDust(e.pos, 2, (float)e.count * VS * VS * VS, false, classColor(2));
            if (breakSounds < 6) {
                ++breakSounds;
                audio_->play((Snd)(SND_GLASS1 + rng_.next() % 3), e.pos, std::min(1.2f, 0.35f + std::log10(1.0f + e.count) * 0.3f),
                             rng_.range(0.85f, 1.2f), SndCat::Effects, 8.0f);
            }
            break;
        case FxType::Impact: {
            particles_.dust(e.pos, 0.5f + e.size * 0.02f, classColor(e.material), std::min(16, 2 + (int)(e.size * 0.1f)));
            audio_->play(e.size > 60.0f ? SND_IMPACT_HEAVY : SND_IMPACT_LIGHT, e.pos, std::min(1.4f, 0.25f + e.size * 0.008f),
                         rng_.range(0.8f, 1.1f), SndCat::Effects, 10.0f);
            if (e.size > 80.0f) shake(std::clamp(e.size * 0.08f / (dist + 5.0f), 0.0f, 0.5f));
            break;
        }
        case FxType::BulletHit:
            if (e.material == 3) particles_.sparks(e.pos, e.dir, 8, 7.0f);
            else if (e.palette) particles_.dust(e.pos + e.dir * 0.1f, 0.25f, classColor(e.material), 3);
            audio_->play((Snd)(SND_DEBRIS1 + rng_.next() % 3), e.pos, 0.5f, rng_.range(0.8f, 1.3f), SndCat::Effects, 5.0f);
            break;
        case FxType::Collapse: {
            // dust, sound and rumble follow the energy the fall releases (m g h), the rumble its distance
            float ds = collapsefx::dustSize(e.energy);
            particles_.collapseDust(e.pos - Vec3(0, std::min(ds, e.size) * 0.3f, 0), ds, rgba(0.7f, 0.66f, 0.6f, 1), collapsefx::dustParticles(e.energy), e.mass, e.material);
            audio_->play(SND_COLLAPSE, e.pos, std::min(1.8f, 0.45f + 0.09f * collapsefx::energyScale(e.energy)), rng_.range(0.85f, 1.05f), SndCat::Effects, 40.0f);
            rumble(collapsefx::rumble(e.energy, dist), collapsefx::rumbleSeconds(e.mass));
            break;
        }
        case FxType::FireStart:
            audio_->play(SND_FIRE_START, e.pos, 0.8f, 1.0f, SndCat::Effects, 8.0f);
            break;
        case FxType::Flame:
            particles_.flame(e.pos, e.dir, e.size);
            break;
        case FxType::Burnout:
            particles_.smokePuff(e.pos, 0.75f, 0.78f);
            break;
        case FxType::Splash:
            particles_.splash(e.pos, std::max(0.5f, e.size));
            audio_->play(SND_SPLASH, e.pos, std::min(1.4f, 0.4f + e.size * 0.2f), rng_.range(0.8f, 1.1f), SndCat::Effects, 12.0f);
            break;
        case FxType::Crater:
            particles_.crater(e.pos, e.size);
            break;
        case FxType::Dust:
            // a crushed storey (count = the voxels laid down as rubble) or a generic puff
            if (e.count > 64) particles_.materialDust(e.pos, e.material, (float)e.count * VS * VS * VS, true, classColor(e.material));
            else particles_.dust(e.pos, e.size, rgba(0.7f, 0.66f, 0.6f, 1), 6);
            break;
        case FxType::Creak:
            // steel and concrete cracking under load: lighter members creak higher
            particles_.dust(e.pos, 0.5f + e.size * 0.7f, rgba(0.72f, 0.68f, 0.62f, 1), 4);
            audio_->play(SND_STRUCT_CREAK, e.pos, std::clamp(0.3f + e.size * 0.45f, 0.3f, 0.85f),
                         std::clamp(1.25f - 0.08f * std::log10(std::max(1.0f, e.mass / 1000.0f)), 0.85f, 1.3f) * rng_.range(0.92f, 1.08f),
                         SndCat::Effects, 26.0f);
            shake(std::clamp(e.size * 0.05f / (dist + 6.0f), 0.0f, 0.08f));
            break;
        case FxType::Groan:
            // a storey about to go: a deep groan (deeper for a heavier block) and the ground trembling
            particles_.dust(e.pos, 1.2f + e.size, rgba(0.72f, 0.68f, 0.62f, 1), 8);
            audio_->play(SND_STRUCT_GROAN, e.pos, std::clamp(0.55f + 0.1f * std::log10(std::max(1.0f, e.mass / 1000.0f)), 0.55f, 1.2f),
                         std::clamp(1.1f - 0.12f * std::log10(std::max(1.0f, e.mass / 1000.0f)), 0.6f, 1.05f) * rng_.range(0.95f, 1.05f),
                         SndCat::Effects, 60.0f);
            rumble(0.35f * collapsefx::rumble(e.mass * 9.81f * 3.0f, dist), 0.8f);
            break;
        }
        if (e.type == FxType::Break || e.type == FxType::GlassShatter) {
            float dtTons = e.count * 0.0156f * (e.material == 2 ? 0.1f : 1.6f);   // 0.25^3 m3 * density
            if (!showcaseActive_) {   // the menu's staged demolition counts for nothing
                demolishedTons_ += dtTons;
                campaign_.onDemolished(dtTons, e.pos);
                objectives_.onDemolished(dtTons, e.pos);
            }
        }
    }
    D.fx().clear();
    int ticks = 0;
    for (const DebrisImpact& di : D.debris().impacts()) {
        if (ticks++ >= 4) break;
        audio_->play((Snd)(SND_DEBRIS1 + rng_.next() % 3), di.p, std::min(0.8f, di.speed * 0.06f), rng_.range(0.8f, 1.3f),
                     SndCat::Effects, 4.0f);
    }
    D.debris().impacts().clear();
}

AudioScene Game::audioSceneFor(GameState s, bool silentRecording) {
    if (silentRecording) return AudioScene::Silent;
    switch (s) {
    case GameState::Oobe:
    case GameState::MainMenu:
    case GameState::MapSelect:
    case GameState::Briefing:
        return AudioScene::MainMenu;
    case GameState::Loading:
    case GameState::LoadFailed:
        return AudioScene::Loading;
    case GameState::Paused:
        return AudioScene::Paused;
    case GameState::Spawning:
    case GameState::Playing:
    case GameState::Dead:
    default:
        return AudioScene::Gameplay;
    }
}

void Game::updateAudioScene() {
    if (!audio_) return;
    audio_->setScene(audioSceneFor(state_, recordShowcaseMode_));
    // menu music rides its own bus: 0.43 puts the default level (70 %) at the old fixed loudness (0.30),
    // the OOBE plays it a little lower
    const AudioSettings& a = settings_.audio;
    audio_->setMusicLevel(a.music / 100.0f * (state_ == GameState::Oobe ? 0.34f : 0.43f), a.musicMute != 0);
    audio_->setUiMuted(a.uiMute != 0);
}

void Game::updateAmbience(float dt) {
    (void)dt;
    if (!sim_) return;
    // Ambience exists only in a world scene. In the menus the showcase keeps simulating the city behind
    // the buttons, but none of its sound is wanted (the scene rules refuse these loops there anyway).
    if (!audio_->sceneAllowsWorld()) return;
    if (!windVoice_) windVoice_ = audio_->loop(SND_WIND_LOOP, Vec3(), 0.0f, false, SndCat::Ambience);
    if (!oceanVoice_) oceanVoice_ = audio_->loop(SND_OCEAN_LOOP, Vec3(), 0.0f, true, SndCat::Ambience, 30.0f);
    if (!cityVoice_) cityVoice_ = audio_->loop(SND_CITY_LOOP, Vec3(), 0.0f, false, SndCat::Ambience);
    Vec3 fwd = camFwd_;
    audio_->setListener(camPos_, fwd, camUp_);
    float height = camPos_.y - sim_->terrain().height(camPos_.x, camPos_.z);
    float wind = std::clamp(0.15f + height / 120.0f, 0.15f, 0.9f);
    if (windVoice_) audio_->setVoice(windVoice_, camPos_, wind);
    float cityVol = (activeMap_.ambientAudio == "desert") ? 0.0f : (activeMap_.ambientAudio == "industrial" ? 0.38f : (settings_.gameplay.timeOfDay == 3 ? 0.15f : 0.3f));
    if (cityVoice_) audio_->setVoice(cityVoice_, camPos_, cityVol);
    // ocean: the nearest shore along the coast line (silent on landlocked desert maps)
    float sea = sim_->data().terrain.seaLevel;
    Vec3 shore = camPos_;
    float best = 1e9f;
    for (int i = 0; i < 16; ++i) {
        float a = i * kPi / 8.0f;
        for (float r = 20.0f; r < 400.0f; r *= 1.6f) {
            Vec3 p = camPos_ + Vec3(std::cos(a) * r, 0, std::sin(a) * r);
            if (sim_->terrain().height(p.x, p.z) < sea) {
                if (r < best) { best = r; shore = Vec3(p.x, sea, p.z); }
                break;
            }
        }
    }
    if (oceanVoice_) audio_->setVoice(oceanVoice_, shore, (activeMap_.hasWater && best < 1e8f) ? 0.8f : 0.0f);
    // storms: gusts on top of the height wind, and the rain itself
    if (windVoice_) audio_->setVoice(windVoice_, camPos_, std::min(1.2f, wind + weather_.out().storm * 0.45f * skyOpen_ + 0.25f * weather_.out().rain));
    weatherAudio();
    // fire crackle at the nearest burning voxel
    const auto& burning = sim_->destruction().burning();
    if (!burning.empty()) {
        Vec3 nearest;
        float nd = 1e9f;
        int n = 0;
        for (auto& kv : burning) {
            if (++n > 64) break;
            int x, y, z;
            unpackVoxel(kv.first, x, y, z);
            Vec3 p((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS);
            float d = length(p - camPos_);
            if (d < nd) { nd = d; nearest = p; }
        }
        float vol = std::min(1.2f, 0.3f + burning.size() / 200.0f);
        if (!fireVoice_) fireVoice_ = audio_->loop(SND_FIRE_LOOP, nearest, vol, true, SndCat::Effects, 6.0f);
        else audio_->setVoice(fireVoice_, nearest, vol);
    } else if (fireVoice_) {
        audio_->stopVoice(fireVoice_, 1.0f);
        fireVoice_ = 0;
    }

}

// ------------------------------------------------------------------ frame --

static std::vector<Vec3>& ballVoxels() {
    static std::vector<Vec3> v;
    if (v.empty()) {
        const float r = 1.2f;
        int n = (int)std::ceil(r / VS);
        for (int y = -n; y < n; ++y)
            for (int z = -n; z < n; ++z)
                for (int x = -n; x < n; ++x) {
                    Vec3 c((x + 0.5f) * VS, (y + 0.5f) * VS, (z + 0.5f) * VS);
                    float d = length(c);
                    if (d <= r && d > r - 0.6f) v.push_back(c);   // shell only
                }
    }
    return v;
}

void Game::buildFrame(float) {
    FrameData& F = frame_;
    F.renderWorld = true;
    Vec3 fwd = camFwd_;
    F.camPos = camPos_;
    F.camFwd = fwd;
    float fov = trailerCamOn_ ? trailerCamFov_ : (float)settings_.video.fov;
    if (state_ == GameState::Playing && pin_.sprint && std::hypot(player_.velocity().x, player_.velocity().z) > 6.0f) fov += 6.0f;
    fov += fovPunch_;
    F.fovY = fov * kDeg2Rad;
    F.aspect = (float)screenW_ / (float)std::max(1, screenH_);
    F.nearZ = 0.05f;
    F.view = Mat4::lookAt(camPos_, camPos_ + fwd, camUp_);
    F.proj = Mat4::perspectiveReverseZ(F.fovY, F.aspect, F.nearZ);
    F.viewProj = F.proj * F.view;
    F.time = time_;
    F.dt = lastDt_;
    F.sand = sand_.get();
    {
        int scrLvl = settings_.effects.effectiveScreen();
        float scrScale = scrLvl <= 0 ? 0.0f : (scrLvl == 1 ? 0.5f : (scrLvl >= 3 ? 1.25f : 1.0f));
        F.flash = std::min(1.0f, flash_ * scrScale);
        float vig = std::max(hurtFlash_, state_ == GameState::Dead ? std::min(0.8f, deathTimer_) : 0.0f);
        if (state_ == GameState::Playing && health_ < 35.0f) vig = std::max(vig, (35.0f - health_) / 70.0f);
        F.vignette = std::min(1.0f, vig * scrScale);
    }
    F.hasWater = activeMap_.hasWater;
    F.pureVoxelTerrain = activeMap_.devOnly && activeMap_.pureVoxelTerrain;
    bool oceanUnderwater = activeMap_.hasWater && camPos_.y < sim_->data().terrain.seaLevel - 0.05f &&
                           sim_->terrain().height(camPos_.x, camPos_.z) < sim_->data().terrain.seaLevel;
    bool hoseUnderwater = sim_->waterSim().voxelFluid().isPointSubmerged(camPos_);
    bool localUnderwater = false;
    {
        float ld = sim_->waterSim().depthAt(camPos_.x, camPos_.z);
        if (ld > 0.08f) {
            float lsy = sim_->waterSim().surfaceYAt(camPos_.x, camPos_.z);
            if (camPos_.y < lsy - 0.03f) localUnderwater = true;
        }
    }
    F.underwater = oceanUnderwater || hoseUnderwater || localUnderwater;
    F.wireframe = settings_.debug.wireframe != 0;
    F.showColliders = settings_.debug.showColliders != 0;
    F.showChunkBounds = settings_.debug.showChunkBounds != 0;
    Destruction& D = sim_->destruction();
    const MaterialTables& mt = D.materials();
    const auto& pal = sim_->data().palette;
    // debris
    for (const Debris& d : D.debris().items()) {
        CubeInstance c;
        c.p = d.p;
        c.q = d.q;
        float fade = std::min(1.0f, (d.maxLife - d.life) / 1.0f);
        c.half = Vec3(d.size * 0.5f * std::max(0.05f, fade));
        c.color = mt.color[d.palette];
        c.flags = (pal[d.palette].flags & (world::PAL_ALWAYS_EMISSIVE)) ? 1u : 0u;
        F.cubes.push_back(c);
    }
    if (doors_) doors_->draw(F, camPos_);
    if (buildingEntities_.active()) buildingEntities_.draw(F, camPos_);
    for (const auto& el : elevators_) if (el) el->draw(F, camPos_);
    // charges
    bool blink = std::fmod(time_, 1.0) < 0.15;
    for (const Charge& ch : charges_) {
        Vec3 p = ch.pos, n = ch.normal;
        if (ch.body) {
            VoxelBody* b = D.body(ch.body);
            if (!b) continue;
            p = b->toWorld(ch.pos);
            n = b->rot.rotate(ch.normal);
        }
        Quat q = Quat::axisAngle(normalize(cross(Vec3(0, 1, 0), n) + Vec3(1e-4f, 0, 0)), std::acos(std::clamp(n.y, -1.0f, 1.0f)));
        float k = ch.size / 2.5f;
        float sc = std::clamp(std::sqrt(k), 0.75f, 2.2f);
        if (c4Mesh_ >= 0) {
            Vec3 rAx = q.rotate(Vec3(sc, 0, 0));
            Vec3 uAx = q.rotate(Vec3(0, sc, 0));
            Vec3 fAx = q.rotate(Vec3(0, 0, sc));
            Vec3 cp = p + n * (0.095f * sc);
            Mat4 mc; mc.identity();
            mc.m[0] = rAx.x; mc.m[1] = rAx.y; mc.m[2] = rAx.z;
            mc.m[4] = uAx.x; mc.m[5] = uAx.y; mc.m[6] = uAx.z;
            mc.m[8] = fAx.x; mc.m[9] = fAx.y; mc.m[10] = fAx.z;
            mc.m[12] = cp.x; mc.m[13] = cp.y; mc.m[14] = cp.z;
            MeshDraw md; md.mesh = c4Mesh_; md.model = mc; md.tint = Vec3(1, 1, 1);
            F.meshes.push_back(md);
            // Tiny blinking armed LED on top of the real v2 C4 pack
            if (blink || ch.fuse >= 0) {
                F.cubes.push_back({p + n * (0.19f * sc), q, Vec3(0.020f * sc), rgba(1, 0.15f, 0.08f, 1), 1u});
                LightSource ls; ls.p = p + n * (0.24f * sc); ls.radius = 2.6f; ls.color = Vec3(1.0f, 0.18f, 0.08f) * 2.5f;
                F.lightSources.push_back(ls);
            }
        } else {
            F.cubes.push_back({p + n * (0.05f * k), q, Vec3(0.16f, 0.05f, 0.11f) * std::sqrt(k), rgba(0.75f, 0.12f, 0.1f, 1), 0});
            F.cubes.push_back({p + n * (0.1f * k), q, Vec3(0.025f), blink || ch.fuse >= 0 ? rgba(1, 0.2f, 0.1f, 1) : rgba(0.2f, 0.05f, 0.05f, 1),
                               blink || ch.fuse >= 0 ? 1u : 0u});
        }
    }
    // rockets (real v2 PG-7V warhead mesh in flight!)
    for (const Rocket& r : rockets_) {
        Vec3 d = normalize(r.v);
        if (rpgWarheadMesh_ >= 0) {
            Vec3 ref = (std::fabs(d.y) > 0.96f) ? Vec3(1, 0, 0) : Vec3(0, 1, 0);
            Vec3 rr = normalize(cross(d, ref));
            Vec3 uu = cross(rr, d);
            // rpgWarheadMesh_ has nose pointing along -Z -> map -Z to flight direction d
            Vec3 cp = r.p - d * 0.42f;
            Mat4 mr; mr.identity();
            mr.m[0] = rr.x; mr.m[1] = rr.y; mr.m[2] = rr.z;
            mr.m[4] = uu.x; mr.m[5] = uu.y; mr.m[6] = uu.z;
            mr.m[8] = -d.x; mr.m[9] = -d.y; mr.m[10] = -d.z;
            mr.m[12] = cp.x; mr.m[13] = cp.y; mr.m[14] = cp.z;
            MeshDraw md; md.mesh = rpgWarheadMesh_; md.model = mr; md.tint = Vec3(1, 1, 1);
            F.meshes.push_back(md);
            F.cubes.push_back({r.p - d * 0.28f, Quat(), Vec3(0.06f), rgba(1, 0.72f, 0.28f, 1), 1});
        } else {
            Quat q = Quat::axisAngle(normalize(cross(Vec3(0, 0, 1), d) + Vec3(0, 1e-4f, 0)), std::acos(std::clamp(d.z, -1.0f, 1.0f)));
            F.cubes.push_back({r.p, q, Vec3(0.06f, 0.06f, 0.45f), rgba(0.35f, 0.38f, 0.3f, 1), 0});
            F.cubes.push_back({r.p - d * 0.5f, q, Vec3(0.07f), rgba(1, 0.7f, 0.3f, 1), 1});
        }
    }
    // wrecking balls and ropes
    auto& bi = sim_->physics().bi();
    for (const Ball& b : balls_) {
        JPH::RVec3 jp;
        JPH::Quat jq;
        bi.GetPositionAndRotation(b.body, jp, jq);
        Vec3 c((float)jp.GetX(), (float)jp.GetY(), (float)jp.GetZ());
        Quat q = fromJ(jq);
        for (const Vec3& o : ballVoxels())
            F.cubes.push_back({c + q.rotate(o), q, Vec3(VS * 0.5f), rgba(0.18f, 0.18f, 0.2f, 1), 0});
        if (b.attached) {
            JPH::RVec3 ap = bi.GetPosition(b.anchor);
            Vec3 a((float)ap.GetX(), (float)ap.GetY(), (float)ap.GetZ());
            Vec3 top = c + Vec3(0, 1.2f, 0);
            Vec3 d = top - a;
            float len = length(d);
            Vec3 dir = len > 1e-3f ? d / len : Vec3(0, -1, 0);
            Quat rq = Quat::axisAngle(normalize(cross(Vec3(0, 1, 0), dir) + Vec3(1e-4f, 0, 0)), std::acos(std::clamp(dir.y, -1.0f, 1.0f)));
            for (float s = 0.0f; s < len; s += 0.45f)
                F.cubes.push_back({a + dir * s, rq, Vec3(0.05f, 0.2f, 0.05f), rgba(0.25f, 0.24f, 0.22f, 1), 0});
        }
    }
    // beach scatter (shells, seaweed, pebbles, driftwood, flowers, grass tufts, rocks) as real meshes
    {
        const auto& sc = sim_->data().scatter;
        const float r = 60.0f + 30.0f * std::clamp(settings_.video.sandQuality, 0, 3);
        int c0x = (int)std::floor((camPos_.x - r) / 64.0f), c1x = (int)std::floor((camPos_.x + r) / 64.0f);
        int c0z = (int)std::floor((camPos_.z - r) / 64.0f), c1z = (int)std::floor((camPos_.z + r) / 64.0f);
        for (int cz = c0z; cz <= c1z; ++cz)
            for (int cx = c0x; cx <= c1x; ++cx) {
                auto it = scatterGrid_.find(packVoxel(cx, 0, cz));
                if (it == scatterGrid_.end()) continue;
                for (uint32_t idx : it->second) {
                    const auto& s = sc[idx];
                    ScatterDraw d;
                    d.p = Vec3(s.x, 0, s.z);
                    d.yaw = s.yaw;
                    d.tilt = 0;
                    d.sink = 0;
                    auto st = scatterState_.find(idx);
                    if (st != scatterState_.end()) {
                        d.p.x += st->second.dx;
                        d.p.z += st->second.dz;
                        d.yaw += st->second.dyaw;
                        d.tilt = st->second.tilt;
                        d.sink = st->second.sink;
                    }
                    float dx = d.p.x - camPos_.x, dz = d.p.z - camPos_.z;
                    if (dx * dx + dz * dz > r * r) continue;
                    d.p.y = sim_->terrain().height(d.p.x, d.p.z);
                    if (sand_ && (s.type <= 3)) d.p.y += sand_->offset(d.p.x, d.p.z);
                    d.scale = std::max(0.3f, s.scale);
                    d.type = (uint8_t)std::min<int>(s.type, 12);
                    F.scatter.push_back(d);
                    if (F.scatter.size() >= 12000) break;
                }
            }
        coastalDebris_.emit(F, camPos_);
    }
    // collider debug view
    if (F.showColliders)
        for (auto& kv : D.bodies()) {
            const VoxelBody& b = *kv.second;
            for (const BoxCollider& bc : b.boxes)
                F.debugBoxes.push_back({b.toWorld(bc.center), b.rot, bc.half, rgba(0.2f, 1.0f, 0.3f, 1), 0});
        }
    // Phase 7H: F5 Debug Structure View (color elements green->red by utilization + graph edges + stats)
    lastStructInfo_ = {};
    if (settings_.debug.structureView != 0) {
        lastStructInfo_ = D.structural().inspectBuilding(camPos_, camFwd_, 120.0f);
        if (lastStructInfo_.valid) {
            if (const BuildingStructure* bs = D.structural().getGraph(lastStructInfo_.buildingId)) {
                int boxCount = 0;
                const int kMaxBoxes = 420;
                for (const StructElement& el : bs->elements) {
                    if (el.state == ElemState::Failed || boxCount >= kMaxBoxes) continue;
                    Vec3 bMin(el.minV[0] * VS, el.minV[1] * VS, el.minV[2] * VS);
                    Vec3 bMax(el.maxV[0] * VS, el.maxV[1] * VS, el.maxV[2] * VS);
                    Vec3 ctr = (bMin + bMax) * 0.5f;
                    Vec3 hlf = vmax((bMax - bMin) * 0.5f, Vec3(0.14f, 0.14f, 0.14f));
                    uint32_t col = rgba(0.15f, 0.95f, 0.25f, 1.0f);
                    if (bs->collapseArmed || bs->toppleTriggered || el.state == ElemState::PreFailing || el.safetyFactor < 1.0f) {
                        float pulse = 0.55f + 0.45f * std::sin((float)time_ * 16.0f);
                        col = rgba(1.0f, 0.08f * pulse, 0.08f, 1.0f);
                    } else if (!el.hasGroundPath) {
                        // Suspended / unsupported element: bright magenta
                        col = rgba(1.0f, 0.15f, 0.95f, 1.0f);
                    } else if (el.grounded) {
                        // Grounded base support: cyan/blue (or orange-red if heavily stressed)
                        float u = std::clamp(el.utilization, 0.0f, 1.0f);
                        col = (u > 0.70f) ? rgba(1.0f, 0.55f, 0.10f, 1.0f) : rgba(0.15f, 0.65f, 1.0f, 1.0f);
                    } else {
                        float u = std::clamp(el.utilization, 0.0f, 1.0f);
                        float r = std::clamp(u * 1.8f, 0.15f, 1.0f);
                        float g = std::clamp((1.0f - u) * 1.6f, 0.15f, 0.95f);
                        col = rgba(r, g, 0.12f, 1.0f);
                    }
                    F.debugBoxes.push_back({ctr, Quat(), hlf, col, 0});
                    ++boxCount;
                    // Draw graph edges as thin cyan/white connectors to downward supports
                    for (const StructEdge& ed : el.edges) {
                        if (!ed.downward || ed.to < 0 || ed.to >= (int)bs->elements.size() || boxCount >= kMaxBoxes) continue;
                        const StructElement& dst = bs->elements[ed.to];
                        if (dst.state == ElemState::Failed) continue;
                        Vec3 mid = (el.centerW + dst.centerW) * 0.5f;
                        Vec3 d = dst.centerW - el.centerW;
                        Vec3 eh(std::max(0.08f, std::fabs(d.x) * 0.45f),
                                std::max(0.08f, std::fabs(d.y) * 0.45f),
                                std::max(0.08f, std::fabs(d.z) * 0.45f));
                        F.debugBoxes.push_back({mid, Quat(), eh, rgba(0.35f, 0.85f, 1.0f, 1.0f), 0});
                        ++boxCount;
                    }
                }
            }
        }
    }
    // particles, lights, props
    particles_.buildInstances(camPos_, F.particles, F.additiveParticles, F.smokeParticles);
    F.volumeSmoke = (sim_ && sim_->volumeSmoke().enabled() && sim_->volumeSmoke().active() && settings_.effects.effectiveSmoke() > 0) ? &sim_->volumeSmoke() : nullptr;
    F.lights = particles_.lights();
    // Dynamic fire cluster point lights from burning voxels so fire illuminates nearby smoke and walls
    if (sim_ && settings_.effects.effectiveLights() > 0 && !D.burning().empty()) {
        struct FireCell { Vec3 sumP; int cnt = 0; };
        std::unordered_map<uint64_t, FireCell> cells;
        for (const auto& kv : D.burning()) {
            int vx, vy, vz;
            unpackVoxel(kv.first, vx, vy, vz);
            int cx = vx >> 3, cy = vy >> 3, cz = vz >> 3; // 2m clusters
            uint64_t ck = ((uint64_t)(uint32_t)(cx + 4096) << 40) | ((uint64_t)(uint32_t)(cy + 512) << 24) | (uint64_t)(uint32_t)(cz + 4096);
            FireCell& fc = cells[ck];
            fc.sumP = fc.sumP + Vec3((vx + 0.5f) * VS, (vy + 0.5f) * VS, (vz + 0.5f) * VS);
            ++fc.cnt;
        }
        std::vector<std::pair<int, Vec3>> clusters;
        clusters.reserve(cells.size());
        for (const auto& kv : cells)
            clusters.push_back({kv.second.cnt, kv.second.sumP * (1.0f / kv.second.cnt)});
        std::sort(clusters.begin(), clusters.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        int added = 0;
        float lscale = settings_.effects.effectiveLights() == 1 ? 0.7f : (settings_.effects.effectiveLights() >= 3 ? 1.25f : 1.0f);
        for (const auto& cl : clusters) {
            if (added >= 12) break;
            float flicker = 0.88f + 0.12f * std::sin((float)time_ * 17.0f + cl.second.x * 1.9f + cl.second.z * 2.3f);
            float strength = std::min(2.1f, 0.50f + std::sqrt((float)cl.first) * 0.28f) * lscale * flicker;
            float radius = std::min(5.0f, 2.3f + std::sqrt((float)cl.first) * 0.40f);
            F.lights.push_back({cl.second + Vec3(0, 0.55f, 0), Vec3(1.0f, 0.30f, 0.04f) * strength, radius, 0.0f, 1.0f});
            ++added;
        }
    }
    const bool pureDevFrame = (((activeMap_.id == "djen_djen_port") || (devEdition() && activeMap_.devOnly)) && activeMap_.pureVoxelTerrain);
    F.props.clear();
    if (!pureDevFrame || pureDevPrefabsLoaded_) {
        props_.visible(camPos_, std::min((float)settings_.video.farDistance, 350.0f), F.props);
        portEntities_.emitArticulatedDraws(F.props, props_);
    }
    F.furniture.clear();
    if (!pureDevFrame && settings_.gameplay.interiorDetail > 0) {
        InteriorBudget ib = Interiors::budgetForDetail(settings_.gameplay.interiorDetail);
        interiors_.visible(camPos_, ib.streamRadiusM + 10.0f, F.furniture);
        int lightCap = std::min(ib.maxLights, 8 + settings_.video.lightQuality * 10);
        interiors_.collectLights(camPos_, ib.streamRadiusM, lightCap, F.light.night, F.lightSources);
    }
    if (hideVehicles_ && !vehicleTemplate_.empty())
        F.props.erase(std::remove_if(F.props.begin(), F.props.end(), [&](const PropDraw& pd) {
            return pd.templateId < vehicleTemplate_.size() && vehicleTemplate_[pd.templateId];
        }), F.props.end());
    F.meshBank = &meshBank_;
    // street lamps switch on at dusk (pools of warm light); traffic signals are always lit
    float lampOn = std::clamp((F.light.night - 0.15f) / 0.35f, 0.0f, 1.0f);
    for (const PropDraw& pd : F.props) {
        if (pd.templateId >= propLights_.size()) continue;
        const PropLight& pl = propLights_[pd.templateId];
        if (!pl.has || (!pl.always && lampOn <= 0)) continue;
        LightSource ls;
        ls.p = pd.model.point(pl.local);
        if (pl.always) {
            ls.radius = 6.0f;
            ls.color = pl.color * 0.6f;
        } else {
            ls.radius = 22.0f;
            ls.color = Vec3(1.0f, 0.72f, 0.42f) * (7.0f * lampOn);   // sodium-ish warm white
            ls.spotCos = 0.2f;                                         // wide cone pointing down
            ls.dir = Vec3(0, -1, 0);
        }
        F.lightSources.push_back(ls);
    }
    if (lampOn > 0.0f && sim_) {
        const float maxDist2 = 170.0f * 170.0f;
        for (const auto& kv : sim_->meshes().chunkNightLights()) {
            for (const Vec3& wp : kv.second) {
                Vec3 d = wp - camPos_;
                if (d.x * d.x + d.y * d.y + d.z * d.z > maxDist2) continue;
                if (F.lightSources.size() >= 192) break;
                LightSource ls;
                ls.p = wp;
                ls.radius = 22.0f;
                ls.color = Vec3(1.0f, 0.72f, 0.42f) * (6.8f * lampOn);
                ls.spotCos = 0.15f;
                ls.dir = Vec3(0, -1, 0);
                F.lightSources.push_back(ls);
            }
            if (F.lightSources.size() >= 192) break;
        }
    }
    if (!hideVehicles_) vehicles_.emitFrame(F, modelPak_, camPos_, settings_.video.preset, F.light.night, settings_.debug.showWheelAxes != 0);
    emitWeaponViewModel(F);
    bots_.emitFrame(F, modelPak_, camPos_, settings_.video.preset);
    if (!hideVehicles_) aircraftFrame();
    weatherFrame(F);
}

void Game::startContractEncounter() {
    if (!campaign_.hasActive()) return;
    const Contract& c = campaign_.active();
    if (c.enemyCount > 0 || c.hostageCount > 0) {
        bots_.spawnEncounter(c.targetPos, c.enemyCount, c.hostageCount, c.tier, settings_.video.preset, sim_.get());
    }
    if (c.convoyCount > 0) {
        vehicles_.spawnConvoy(c.targetPos, c.convoyCount, sim_.get());
    }
    hint("Contract active: " + c.title, 4.0f);
}

void Game::handleIcbmKey() {
    if (!campaign_.canUseIcbm()) {
        hint("ICBM Silo locked in Company mode. Unlock at HQ [" + keyOf(ACT_HQ) + "] ($12000).", 3.5f);
        return;
    }
    if (vehicles_.icbm().phase != 0) {
        hint("ICBM already in flight: " + vehicles_.icbm().status, 2.5f);
        return;
    }
    // Raycast forward from camera to designate target on terrain/city, or launch if already designated
    if (!vehicles_.icbm().hasTarget) {
        Vec3 tgt = camPos_ + camFwd_ * 260.0f;
        tgt.y = sim_->terrain().height(tgt.x, tgt.z);
        vehicles_.setIcbmTarget(tgt);
        hint("ICBM target locked. Press [" + keyOf(ACT_ICBM) + "] again to launch the strike.", 4.0f);
        campaign_.sayRadio("HQ: Target coordinates locked. Press [" + keyOf(ACT_ICBM) + "] to authorize the ICBM launch.");
    } else {
        if (vehicles_.launchIcbm()) {
            hint("ICBM LAUNCH AUTHORIZED - 3.5s countdown!", 4.5f);
            campaign_.sayRadio("HQ: Launch confirmed! Minuteman III clearing silo.");
            audio_->play2D(SND_ICBM_LAUNCH, 1.0f, 1.0f);
        }
    }
}

void Game::triggerIcbmImpact(const Vec3& pos) {
    // Massive multi-ring voxel crater + shockwave + auto slow-mo
    // ICBM yield: strongest weapon by far, with physically bounded power (6.5) so terrain crater stays ~28-32m
    explodeAt(pos, 22.0f, 6.5f);
    explodeAt(pos + Vec3(11, 0, 0), 13.0f, 4.2f);
    explodeAt(pos + Vec3(-11, 0, 0), 13.0f, 4.2f);
    explodeAt(pos + Vec3(0, 0, 11), 13.0f, 4.2f);
    explodeAt(pos + Vec3(0, 0, -11), 13.0f, 4.2f);
    if (settings_.gameplay.autoSlowMo) autoSlowMoTimer_ = 2.8f;
    shake(1.0f);
    campaign_.onIcbmImpact(pos);
    hint("ICBM IMPACT CONFIRMED!", 5.0f);
}


void Game::initWeaponModels() {
    auto packCol = [](float r, float g, float b, float gl = 0.35f) -> uint32_t {
        auto c = [](float v) -> uint32_t { return (uint32_t)std::clamp((int)std::lround(v * 255.0f), 0, 255); };
        return c(r) | (c(g) << 8) | (c(b) << 16) | (c(gl) << 24);
    };
    auto addBox = [&](SmoothMesh& m, Vec3 ctr, Vec3 sz, uint32_t col) {
        Vec3 h = sz * 0.5f;
        struct F { Vec3 n; Vec3 v[4]; };
        F faces[6] = {
            {{ 1,0,0}, {{ h.x,-h.y,-h.z},{ h.x, h.y,-h.z},{ h.x, h.y, h.z},{ h.x,-h.y, h.z}}},
            {{-1,0,0}, {{-h.x,-h.y, h.z},{-h.x, h.y, h.z},{-h.x, h.y,-h.z},{-h.x,-h.y,-h.z}}},
            {{0, 1,0}, {{-h.x, h.y,-h.z},{-h.x, h.y, h.z},{ h.x, h.y, h.z},{ h.x, h.y,-h.z}}},
            {{0,-1,0}, {{-h.x,-h.y, h.z},{-h.x,-h.y,-h.z},{ h.x,-h.y,-h.z},{ h.x,-h.y, h.z}}},
            {{0,0, 1}, {{-h.x,-h.y, h.z},{ h.x,-h.y, h.z},{ h.x, h.y, h.z},{-h.x, h.y, h.z}}},
            {{0,0,-1}, {{ h.x,-h.y,-h.z},{-h.x,-h.y,-h.z},{-h.x, h.y,-h.z},{ h.x, h.y,-h.z}}},
        };
        for (const auto& f : faces) {
            uint32_t base = (uint32_t)m.v.size();
            for (int k = 0; k < 4; ++k) {
                Vec3 p = ctr + f.v[k];
                m.v.push_back({p.x, p.y, p.z, f.n.x, f.n.y, f.n.z, col});
            }
            m.idx.push_back(base+0); m.idx.push_back(base+1); m.idx.push_back(base+2);
            m.idx.push_back(base+0); m.idx.push_back(base+2); m.idx.push_back(base+3);
        }
    };

    // Build crisp voxel-art viewmodels from VoxelArsenalData.h (orienting model +X barrel -> ArchGame -Z forward)
    auto buildVoxelModel = [&](const char* name, const arsenal::VoxelItem* items, int count,
                               float voxSize, float pivX, float pivY, float pivZ) -> int {
        SmoothMesh m; m.name = name;
        m.v.reserve(count * 8);
        m.idx.reserve(count * 12);
        for (int i = 0; i < count; ++i) {
            const auto& v = items[i];
            const auto& rgb = arsenal::kPalette[(v.color < 24) ? v.color : 0];
            // Metallicness/gloss hint tuned to v2 weapon palette
            float rough = (v.color == 2 || v.color == 3 || v.color == 4 || v.color == 5 || v.color == 17 || v.color == 18 || v.color == 19) ? 0.68f : 0.26f;
            // Convert sRGB palette to LINEAR to match ArchGame Renderer.cpp:1013 pow(c, 2.2f)!
            uint32_t col = packCol(
                std::pow(rgb.r / 255.0f, 2.2f),
                std::pow(rgb.g / 255.0f, 2.2f),
                std::pow(rgb.b / 255.0f, 2.2f),
                rough
            );
            Vec3 c{
                (v.z - pivZ) * voxSize,
                (v.y - pivY) * voxSize,
               -(v.x - pivX) * voxSize   // +X muzzle -> -Z forward!
            };
            addBox(m, c, {voxSize, voxSize, voxSize}, col);
        }
        return meshBank_.add(std::move(m));
    };

    // 1. AK-47 / AKM Kalashnikov v2 (1.5 cm approved micro-voxel model)
    akMesh_ = buildVoxelModel("voxel_ak47_v2", arsenal::kAk47Voxels, arsenal::kAk47VoxelsCount, 0.015f, 26.0f, 13.5f, 5.0f);
    logf("weapon: AK-47 v2 loaded from approved VoxelArsenal (mesh=%d, vox=%d)", akMesh_, arsenal::kAk47VoxelsCount);

    // 2. RPG-7 Launcher Body v2 (1.75 cm, split from PG-7V warhead so reload animation works!)
    rpgMesh_ = buildVoxelModel("voxel_rpg7_body_v2", arsenal::kRpg7BodyVoxels, arsenal::kRpg7BodyVoxelsCount, 0.0175f, 34.0f, 13.0f, 6.0f);
    logf("weapon: RPG-7 v2 body loaded from approved VoxelArsenal (mesh=%d, vox=%d)", rpgMesh_, arsenal::kRpg7BodyVoxelsCount);

    // 2b. RPG-7 PG-7V removable warhead v2 (slides smoothly back into muzzle on reload)
    rpgWarheadMesh_ = buildVoxelModel("voxel_pg7v_v2", arsenal::kPg7vWarheadVoxels, arsenal::kPg7vWarheadVoxelsCount, 0.0175f, 34.0f, 13.0f, 6.0f);
    logf("weapon: PG-7V v2 warhead loaded from approved VoxelArsenal (mesh=%d, vox=%d)", rpgWarheadMesh_, arsenal::kPg7vWarheadVoxelsCount);

    // 2c. C4 Demolition Pack v2 (1.25 cm, Tool::Explosives)
    c4Mesh_ = buildVoxelModel("voxel_c4_v2", arsenal::kC4Voxels, arsenal::kC4VoxelsCount, 0.0125f, 13.0f, 8.0f, 10.0f);
    logf("weapon: C4 v2 pack loaded from approved VoxelArsenal (mesh=%d, vox=%d)", c4Mesh_, arsenal::kC4VoxelsCount);

    // 2d. Demolition Sledgehammer v2 (1.5 cm, Tool::Hammer)
    hammerMesh_ = buildVoxelModel("voxel_hammer_v2", arsenal::kHammerVoxels, arsenal::kHammerVoxelsCount, 0.015f, 22.0f, 10.0f, 6.0f);
    logf("weapon: Sledgehammer v2 loaded from approved VoxelArsenal (mesh=%d, vox=%d)", hammerMesh_, arsenal::kHammerVoxelsCount);

    // 2e. F-1 Frag Grenade v2 (1.0 cm)
    grenadeMesh_ = buildVoxelModel("voxel_grenade_v2", arsenal::kGrenadeVoxels, arsenal::kGrenadeVoxelsCount, 0.010f, 8.0f, 10.0f, 8.0f);

    // 3. Muzzle flash star
    {
        SmoothMesh m; m.name = "proc_muzzle_flash";
        uint32_t fl = packCol(1.0f, 0.85f, 0.35f, 1.0f);
        addBox(m, {0, 0, 0}, {0.14f, 0.03f, 0.16f}, fl);
        addBox(m, {0, 0, 0}, {0.03f, 0.14f, 0.16f}, fl);
        flashMesh_ = meshBank_.add(std::move(m));
    }
}

void Game::emitWeaponViewModel(FrameData& f) {
    if (state_ != GameState::Playing || myPlane_ >= 0 || vehicles_.occupiedIndex() >= 0 || portEntities_.isOccupied()) return;
    int mesh = -1;
    if (tool_ == Tool::Rifle) mesh = akMesh_;
    else if (tool_ == Tool::Rocket) mesh = rpgMesh_;
    else if (tool_ == Tool::Explosives) mesh = c4Mesh_;
    else if (tool_ == Tool::Hammer) mesh = hammerMesh_;
    if (mesh < 0) return;

    Vec3 fwd = normalize(camFwd_);
    Vec3 right = normalize(cross(fwd, camUp_));
    Vec3 up = cross(right, fwd);

    float hs = std::hypot(player_.velocity().x, player_.velocity().z);
    float bobK = std::min(1.0f, hs / 6.0f);
    float swayX = std::sin(player_.bobPhase()) * 0.012f * bobK + std::sin((float)time_ * 2.1f) * 0.003f;
    float swayY = std::cos(player_.bobPhase() * 2.0f) * 0.009f * bobK + std::cos((float)time_ * 4.2f) * 0.002f;
    float reloadDip = (reload_ > 0.0f) ? std::sin(std::clamp(reload_ / 1.8f, 0.0f, 1.0f) * 3.14159f) * 0.18f : 0.0f;
    float kickBack = std::min(0.12f, recoil_ * 1.1f);

    Vec3 pos;
    if (photoMode_) {
        // World-model visible at player's right hand in third-person Photo Mode
        Vec3 pf = player_.flatForward();
        Vec3 pr = player_.right();
        pos = player_.eye() - Vec3(0, 0.32f, 0) + pf * 0.42f + pr * 0.24f;
        fwd = pf; right = pr; up = Vec3(0, 1, 0);
    } else {
        // Tuned per-weapon first-person framing so every approved v2 voxel model reads cleanly (no rear-tube clipping!)
        if (tool_ == Tool::Rocket) {
            pos = camPos_ + fwd * (0.76f - kickBack) + right * (0.28f + swayX) - up * (0.18f + swayY + reloadDip);
        } else if (tool_ == Tool::Rifle) {
            pos = camPos_ + fwd * (0.56f - kickBack) + right * (0.22f + swayX) - up * (0.17f + swayY + reloadDip);
        } else if (tool_ == Tool::Explosives) {
            pos = camPos_ + fwd * (0.44f - kickBack) + right * (0.18f + swayX) - up * (0.18f + swayY + reloadDip);
        } else if (tool_ == Tool::Hammer) {
            pos = camPos_ + fwd * (0.52f - kickBack) + right * (0.25f + swayX) - up * (0.20f + swayY + reloadDip);
        } else {
            pos = camPos_ + fwd * (0.50f - kickBack) + right * (0.24f + swayX) - up * (0.20f + swayY + reloadDip);
        }
    }

    Mat4 m; m.identity();
    m.m[0] = right.x; m.m[1] = right.y; m.m[2] = right.z;
    m.m[4] = up.x;    m.m[5] = up.y;    m.m[6] = up.z;
    m.m[8] = -fwd.x;  m.m[9] = -fwd.y;  m.m[10] = -fwd.z;
    m.m[12] = pos.x;  m.m[13] = pos.y;  m.m[14] = pos.z;

    if (!photoMode_) {
        auto rotX = [](float a) {
            Mat4 r; r.identity();
            float c = std::cos(a), s = std::sin(a);
            r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
            return r;
        };
        auto rotY = [](float a) {
            Mat4 r; r.identity();
            float c = std::cos(a), s = std::sin(a);
            r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
            return r;
        };
        auto rotZ = [](float a) {
            Mat4 r; r.identity();
            float c = std::cos(a), s = std::sin(a);
            r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c;
            return r;
        };
        if (tool_ == Tool::Rocket) {
            // Slight inward yaw so the PGO-7 scope, wood shield, grips & PG-7V warhead show clearly
            m = m * rotY(0.14f) * rotX(-0.04f);
        } else if (tool_ == Tool::Rifle) {
            m = m * rotY(0.08f);
        } else if (tool_ == Tool::Explosives) {
            // Tilt C4 pack toward the eye so the glowing green LCD timer, LEDs & keypad are visible!
            m = m * rotY(-0.35f) * rotX(0.48f);
        } else if (tool_ == Tool::Hammer) {
            // Upright angled swing posture showing forged octagonal head & safety collar
            m = m * rotY(-0.22f) * rotX(0.65f) * rotZ(0.25f);
        }
    }

    MeshDraw md;
    md.mesh = mesh;
    md.model = m;
    md.tint = Vec3(1, 1, 1);
    f.meshes.push_back(md);

    // RPG-7 warhead animation (literal ArchGame_Ultra.cpp L8922-8936):
    // Hidden immediately after firing (>0.65s); smoothly slides 0.52m into muzzle during 0..0.65s; seated when ready!
    if (tool_ == Tool::Rocket && rpgWarheadMesh_ >= 0 && rockets_left_ > 0) {
        float rt = std::max(rpgWarheadReload_, reload_);
        if (rt <= 0.65f) {
            float u = std::clamp(rt / 0.65f, 0.0f, 1.0f);
            float smooth = u * u * (3.0f - 2.0f * u);
            Vec3 wOff = fwd * (0.22f + smooth * 0.52f) - up * (smooth * 0.05f);
            Mat4 mw = m;
            mw.m[12] += wOff.x; mw.m[13] += wOff.y; mw.m[14] += wOff.z;
            MeshDraw wd; wd.mesh = rpgWarheadMesh_; wd.model = mw; wd.tint = Vec3(1, 1, 1);
            f.meshes.push_back(wd);
        }
    }

    // Muzzle flash + dynamic light on shot
    if (muzzleFlashTimer_ > 0.0f && tool_ == Tool::Rifle && flashMesh_ >= 0) {
        Vec3 mp = pos + fwd * 0.56f + up * 0.02f;
        Mat4 mf = m;
        mf.m[12] = mp.x; mf.m[13] = mp.y; mf.m[14] = mp.z;
        MeshDraw fd; fd.mesh = flashMesh_; fd.model = mf; fd.tint = Vec3(1.0f, 0.9f, 0.5f); fd.emissive = 2.5f;
        f.meshes.push_back(fd);
        LightSource ls; ls.p = mp; ls.radius = 8.0f; ls.color = Vec3(1.0f, 0.75f, 0.35f) * 6.0f;
        f.lightSources.push_back(ls);
    }
}

void Game::callB52BombingRun(const Vec3& target) {
    // Drop a linear carpet of 6 MK-82 500lb bombs across the target point from B-52 altitude!
    Vec3 dir = normalize(Vec3(0.8f, 0.0f, -0.6f));
    for (int i = -2; i <= 3; ++i) {
        Vec3 p = target + dir * (i * 14.0f);
        p.y = sim_->terrain().height(p.x, p.z) + 0.5f;
        explodeAt(p, 7.5f, 3.2f);
    }
    campaign_.sayRadio("B-52H BUFF: Bombs away! Six MK-82s on target.");
    hint("B-52H carpet bombing strike delivered!", 4.0f);
}


void Game::resetEntireWorld() {
    std::string mapSaveDir = activeMap_.saveDir.empty()
        ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id))
        : activeMap_.saveDir;
    std::error_code ec;
    std::filesystem::remove(mapSaveDir + "/water_state.bin", ec);
    std::filesystem::remove(mapSaveDir + "/scatter.bin", ec);
    std::filesystem::remove(mapSaveDir + "/interiors.bin", ec);
    std::filesystem::remove_all(mapSaveDir + "/sand", ec);
    if (sim_) sim_->waterSim().clearAll();
    if (loader_.joinable()) loader_.join();
    if (sim_ && state_ != GameState::Loading && state_ != GameState::LoadFailed && !frame_.menuVideoBg) {
        clearBalls();
        player_.shutdown();
        vehicles_.shutdown(sim_.get());
        interiors_.shutdown(sim_->physics());
        props_.shutdown(sim_->physics());
    } else {
        clearBalls();
    }
    charges_.clear(); rockets_.clear(); bombs_.clear(); bullets_.clear();
    planes_.clear(); myPlane_ = -1; scatterGrid_.clear(); scatterState_.clear(); coastalDebris_.clear();
    scatterDirty_ = false;
    demolishedTons_ = 0.0f;
    demolishedShown_ = 0.0f;
    enterAfterLoad_ = true;
    beginLoading();
}

void Game::executeCommand(const std::string& raw) {
    size_t a = raw.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return;
    size_t b = raw.find_last_not_of(" \t\r\n");
    std::string cmd = raw.substr(a, b - a + 1);
    for (char& c : cmd) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    while (cmd.size() > 1 && cmd[0] == '/' && cmd[1] == '/') cmd.erase(0, 1);

    if (cmd == "/clear" || cmd == "clear" || cmd == "/reset") {
        hint("Clearing all water, debris & resetting entire world...", 4.0f);
        audio_->play2D(SND_UI_CLICK, 0.8f);
        resetEntireWorld();
    } else if (cmd == "/clear water" || cmd == "/clearwater") {
        tutSig_.weatherCommands++;
        if (sim_) sim_->waterSim().clearAll();
        std::string mapSaveDir = activeMap_.saveDir.empty()
            ? (saveRoot_ + "/" + (activeMap_.id.empty() ? "coastal_city" : activeMap_.id))
            : activeMap_.saveDir;
        std::error_code ec;
        std::filesystem::remove(mapSaveDir + "/water_state.bin", ec);
        hint("All water cleared!", 3.0f);
        audio_->play2D(SND_UI_CLICK, 0.8f);
    } else if (cmd == "/tsunami") {
        hint("Tsunami feature removed.", 2.5f);
    } else if (cmd == "/rain" || cmd == "/rain on") {
        if (sim_) { weather_.forceRain(2); hint("Heavy Storm Rain ON", 2.5f); }
    } else if (cmd == "/rain light") {
        if (sim_) { weather_.forceRain(1); hint("Light Rain ON", 2.5f); }
    } else if (cmd == "/rain off" || cmd == "/weather clear") {
        if (sim_) { weather_.forceRain(0); hint("Rain OFF", 2.5f); }
    } else if (cmd == "/sunshower") {
        tutSig_.weatherCommands++;
        if (sim_) {
            weather_.toggleSunshower();
            hint(weather_.sunshowerForced() ? "Sunshower: rain in the sunshine (look away from the sun for a rainbow)" : "Sunshower over", 3.0f);
        }
    } else if (cmd == "/storm") {
        if (sim_) { weather_.toggleStorm(); hint(weather_.out().manualStorm ? "Thunderstorm rolling in" : "Storm clearing", 2.5f); }
    } else if (cmd == "/lightning") {
        if (sim_ && !weather_.requestStrike(&sim_->data())) hint("No storm: press F2 first", 2.5f);
    } else if (cmd.rfind("/elevator", 0) == 0 || cmd.rfind("/lift", 0) == 0) {
        if (!elevatorCommand(cmd)) hint("Unknown command. Try: /clear | /clear water | /tsunami | /storm | /sunshower | /rain | /rain off | /lightning", 3.5f);
    } else {
        hint("Unknown command. Try: /clear | /clear water | /tsunami | /storm | /sunshower | /rain | /rain off | /lightning", 3.5f);
    }
}

}  // namespace ag
