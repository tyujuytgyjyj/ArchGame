// Phase 8: Map definition (map.json), MapCatalog scanner, per-map save/progress,
// preview.ppm loader, and legacy world/ + world_save/ compatibility migration.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"

namespace world {

enum class ObjectiveType : int {
    DestroyTarget = 0,
    DestroyTonnage = 1,
    StealExtract = 2,
    ReachPoint = 3,
    ProtectAsset = 4,
    SurviveTimer = 5,
    ClearEnemies = 6,
    Count
};

struct ObjectiveDef {
    std::string id;
    std::string title;
    std::string description;
    ObjectiveType type = ObjectiveType::DestroyTonnage;
    bool optional = false;
    ag::Vec3 targetPos{0, 0, 0};
    float targetRadius = 30.0f;
    int targetBuildingId = -1;
    float targetTons = 50.0f;
    float targetPct = 0.0f;
    int targetCount = 0;
    ag::Vec3 exitPos{0, 0, 0};
    float exitRadius = 20.0f;
    float timerSeconds = 0.0f;
    float alarmSeconds = 0.0f;
    int alarmGuards = 0;
    float maxDamageTons = 15.0f;
    int rewardMoney = 2000;
    int rewardXp = 200;
};

struct MapPoiDef {
    std::string name;
    ag::Vec3 pos{0, 0, 0};
    float yaw = 0.0f;
};

struct MapProgress {
    int bestMedal = 0;         // 0=None, 1=Bronze, 2=Silver, 3=Gold
    float bestTimeSec = 0.0f;  // 0 = not completed yet
    int completions = 0;
    std::vector<std::string> completedObjectives;

    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

struct MapPreview {
    int grid = 0;  // downsampled square grid size (e.g. 24x24) for fast UI card rendering
    std::vector<uint32_t> colors;  // RGBA8 packed (row-major [z * grid + x])

    bool loadPpm(const std::string& path, int targetGrid = 24);
};

struct MapInfo {
    int schemaVersion = 1;
    std::string id;
    std::string displayName;
    std::string description;
    float sizeMeters = 1024.0f;
    std::string difficulty = "Medium";
    std::string generator;
    uint32_t seed = 0;

    ag::Vec3 spawnPos{0, 8, 0};
    float spawnHeadingDeg = 0.0f;
    float timeOfDay = 15.0f;
    std::string weather = "clear";
    float seaLevel = 0.0f;
    bool hasWater = true;
    bool desertSand = false;
    std::string ambientAudio = "coastal";
    std::string previewImage = "preview.ppm";
    bool hidden = false;          // not listed in Map Select (the tutorial's proving ground)
    bool devOnly = false;
    bool pureVoxelTerrain = false;  // DEV: skip smooth heightmap terrain mesh; world is 100% voxels
    bool spawnIcbm = false;         // opt-in only: spawn ICBM ONLY if true AND icbm_pos [x,y,z] is set
    bool hasIcbmPos = false;
    ag::Vec3 icbmPos{0, 0, 0};         // laboratory / test content: only registered by a development build

    std::vector<std::string> allowedTools;
    std::vector<std::string> allowedVehicles;
    std::vector<std::string> allowedAircraft;
    std::vector<std::string> tips;
    std::vector<MapPoiDef> pois;

    float goldSeconds = 180.0f;
    float silverSeconds = 320.0f;
    float bronzeSeconds = 540.0f;
    std::vector<ObjectiveDef> objectives;

    // Resolved runtime paths & metadata
    std::string mapDir;       // e.g. maps/desert_base
    std::string dataDir;      // directory containing world.manifest & voxels.pak (may point to legacy world/)
    std::string saveDir;      // e.g. world_save/desert_base
    uint64_t diskSizeBytes = 0;
    bool dataAvailable = false;
    MapProgress progress;
    MapPreview preview;

    bool allowsVehicle(const std::string& name) const;
    bool allowsAircraft(const std::string& name) const;
    bool allowsAnyAircraft() const { return !allowedAircraft.empty(); }
    int primaryObjectiveCount() const;
    int bonusObjectiveCount() const;
};

// Strict JSON parser & validator for map.json. Returns false with a clear error message on invalid files.
bool parseMapJson(const std::string& path, MapInfo& out, std::string& err);
bool parseMapJsonString(const std::string& jsonText, MapInfo& out, std::string& err);

const char* objectiveTypeName(ObjectiveType t);
const char* medalName(int medal);

class MapCatalog {
public:
    // Scans mapsRoot/*/map.json, applies legacy worldDir compatibility shim for coastal_city,
    // loads per-map progress from saveRoot/<map_id>/progress.ini and preview.ppm thumbnails.
    // devMapsRoot is empty in the official build: development content (maps flagged "dev_only") is then
    // never registered, wherever it was found, so it cannot be listed, selected or loaded by id.
    void scan(const std::string& mapsRoot, const std::string& legacyWorldDir, const std::string& saveRoot,
              const std::string& devMapsRoot = std::string());

    // The maps a player can pick; hidden ones are reachable only through find().
    const std::vector<MapInfo>& maps() const { return maps_; }
    std::vector<MapInfo>& maps() { return maps_; }
    const MapInfo* find(const std::string& id) const;
    MapInfo* findMut(const std::string& id);
    const std::vector<std::string>& warnings() const { return warnings_; }

    // One-time backward-compatible migration of legacy world_save/sand + scatter.bin into world_save/coastal_city/.
    // Leaves world_save/profile.sav global at saveRoot/profile.sav.
    static bool migrateLegacySave(const std::string& saveRoot, const std::string& mapId, std::string& note);

    // Creates a default MapInfo when launching directly with a raw world directory that has no map.json.
    static MapInfo makeLegacyFallback(const std::string& worldDir, const std::string& saveRoot);

private:
    std::vector<MapInfo> maps_;
    std::vector<MapInfo> hidden_;
    std::vector<std::string> warnings_;
};

}  // namespace world
