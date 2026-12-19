// Phase 9: Data-driven Interiors & Furniture system.
// Loads runtime_catalog.json + ACPR furniture templates (ext default, base fallback),
// detects rooms deterministically in C++ (exact parity with rooms.py), furnishes
// buildings lazily around the player, handles destruction/fire/live-load/lighting/
// interaction/bot-cover, and persists only modified items sparsely per map.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Math.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "game/FrameData.h"
#include "physics/Physics.h"
#include "voxel/Mesher.h"
#include "world/WorldData.h"

namespace ag {

struct RoomDoor {
    char side = 'W';  // 'W', 'E', 'N', 'S'
    int a0 = 0;       // inclusive start along side (world voxels)
    int a1 = 0;       // exclusive end along side (world voxels)
};

struct DetectedRoom {
    int u0 = 0, v0 = 0, u1 = 0, v1 = 0;  // world voxels (local to building grid)
    int floorY = 0;
    int clear = 9;
    bool corridor = false;
    bool isVirtual = false;
    uint8_t realWalls = 0xF;  // bit0=W, bit1=S, bit2=E, bit3=N (only real physical walls allow wall-mounted items)
    std::string kind;
    std::vector<RoomDoor> doors;

    int w() const { return u1 - u0; }
    int d() const { return v1 - v0; }
    float areaM2() const { return (float)(w() * d()) * (world::gVoxelSize * world::gVoxelSize); }
};

struct FurnAssetDef {
    std::string id;
    std::string group;
    std::string wallMode;      // "wall", "free", "ceiling", "surface", "corner"
    bool againstWall = false;
    bool corner = false;
    int clearanceVox = 0;
    float minRoomM2 = 0.0f;
    bool providesSurface = false;
    int mountHeightVox = 0;
    float weight = 1.0f;
    uint16_t defaultFlags = 1;
    bool isRug = false;
    bool isEmissive = false;
    bool isDoor = false;
    std::vector<int> templates;  // indices into variants/templates
};

struct FurnVariantDef {
    std::string name;
    int assetIdx = -1;
    int sx = 0, sy = 0, sz = 0;
    float massKg = 10.0f;
    float massScaleBase = 1.0f;
    int surfaceY = 0;
    bool emissive = false;
    bool flammable = false;
};

struct RoomRecipe {
    std::vector<int> anchors;
    std::vector<int> walls;
    std::vector<int> freeItems;
    std::vector<int> stacks;
    std::vector<int> rugs;
    std::vector<int> lights;
    std::vector<int> decor;
};

struct FurnPlacement {
    int assetIdx = -1;
    int templateId = -1;
    int x = 0, z = 0;       // 12.5 cm room-local min corner
    int ex = 0, ez = 0;     // rotated footprint in 12.5 cm voxels
    int y = 0, h = 0;       // 12.5 cm vertical offset & height
    int yawDeg = 0;         // 0, 90, 180, 270
    int parent = -1;
    bool isLayer = false;   // rug / mat (dropped first when density reduced)
    bool isEmissive = false;
    bool isDoor = false;
    bool flammable = false;
};

struct FurnItem {
    uint64_t key = 0;       // (buildingId << 24) | (floorIdx << 16) | localIdx
    uint32_t buildingId = 0;
    uint16_t floorIdx = 0;
    uint16_t templateId = 0;
    int assetIdx = -1;
    Vec3 pos;               // world position of placement pivot (y = bottom)
    float yaw = 0.0f;       // radians
    float massKg = 10.0f;
    float hp = 80.0f;
    float maxHp = 80.0f;
    Vec3 halfExt{0.3f, 0.3f, 0.3f};
    bool isLayer = false;
    bool isEmissive = false;
    bool isDoor = false;
    bool doorOpen = false;
    bool flammable = false;
    bool destroyed = false;
    bool moved = false;
    bool burning = false;
    float burnTime = 0.0f;
    JPH::BodyID bodyId;
};

struct FurnDelta {
    uint8_t state = 0;      // 1 = destroyed, 2 = moved
    float x = 0, y = 0, z = 0, yaw = 0;
};

struct InteriorStats {
    int loadedBuildings = 0;
    int loadedFloors = 0;
    int activeItems = 0;
    int activeColliders = 0;
    int burningItems = 0;
    int dynamicConverted = 0;
    int meshedTemplates = 0;
    int totalTemplates = 0;
    int interiorWallVoxels = 0;
    bool usingBaseFallback = false;
    float lastUpdateMs = 0.0f;
    float maxUpdateMs = 0.0f;
};

struct InteriorBudget {
    float streamRadiusM = 55.0f;
    int floorWindow = 1;          // +- floors around player
    int maxItemsPerBuilding = 45;
    int maxDynamicBodies = 12;
    int maxFurnishPerFrame = 1;
    int maxCollidersPerFrame = 24;
    int maxLights = 8;
    float densityScale = 0.55f;
};

class Interiors {
public:
    // Exact 1:1 C++ port of tools/furniturepack/rooms.py (public for parity tests).
    static std::vector<int> detectFloors(const uint8_t* solid, int sy, int sv, int su,
                                         float solidFrac = 0.55f, float airFrac = 0.45f);
    static std::vector<DetectedRoom> detectRoomsFromWalk(const uint8_t* walk, int sv, int su,
                                                         int floorY, int clear = 9, int erode = 2,
                                                         int minCells = 24, int minDim = 3);
    static std::vector<DetectedRoom> detectRooms(const uint8_t* solid, int sy, int sv, int su,
                                                 int floorY, int clear = 9, int erode = 2,
                                                 int minCells = 24, int minDim = 3);
    static void classifyRooms(const std::string& bkind, std::vector<DetectedRoom>& rooms,
                              int floorIndex, uint32_t seed);
    static std::vector<DetectedRoom> subdivideVirtualRooms(const std::vector<DetectedRoom>& rooms,
                                                           int maxZoneDim = 32);
    static const char* buildingKindStr(uint8_t kind);
    static InteriorBudget budgetForDetail(int interiorDetail);

    // Load catalog + ACPR templates (ext by default, automatic base fallback).
    bool init(const world::World& w, const MaterialTables& mt, const std::string& dataDir,
              bool forceBaseFallback = false);
    void shutdown(Physics& phys);

    // Deterministic room furnisher (public for unit tests & 200+ room validation).
    std::vector<FurnPlacement> furnishRoom(const DetectedRoom& room, uint32_t seed,
                                           float density = 1.0f, int maxItems = 40) const;

    // Lazy streaming, support-loss check, fire spread, collider budget.
    void update(const Vec3& focus, float dt, VoxelWorld& vw, Destruction& dest,
                Physics& phys, const Settings& settings);

    // Force-furnish a single building synchronously (for headless tests & certification).
    int furnishBuildingSync(uint32_t buildingId, VoxelWorld& vw, Destruction* dest,
                            Physics* phys, int interiorDetail = 2, bool buildWalls = false);

    // Rendering & lighting hooks.
    void visible(const Vec3& cam, float radius, std::vector<PropDraw>& out) const;
    void collectLights(const Vec3& cam, float radius, int maxLights, float night,
                       std::vector<LightSource>& out) const;

    // Lazy per-template mesh access for Renderer.
    int templateCount() const { return (int)templates_.size(); }
    bool meshReady(int tid) const { return tid >= 0 && tid < (int)meshBuilt_.size() && meshBuilt_[tid] != 0; }
    const MeshData& ensureMesh(int tid);
    const MeshData& mesh(int tid) const { return meshes_[tid]; }
    const world::PropTemplate& tmpl(int tid) const { return templates_[tid]; }
    uint32_t meshGeneration() const { return meshGen_; }

    // Destruction, fire, interaction & bot cover hooks.
    int extinguish(const Vec3& center, float radius);
    void blast(const Vec3& center, float radius, float power, Destruction& dest, Physics& phys,
               const Settings& settings);
    bool bulletHit(const Vec3& point, const Vec3& dir, float energy, Destruction& dest,
                   Physics& phys, const Settings& settings, uint64_t exactKey = 0);
    void ignite(const Vec3& center, float radius);
    bool interact(const Vec3& eye, const Vec3& fwd, Destruction& dest, Physics& phys,
                  std::string& outPrompt);
    bool findCoverNear(const Vec3& pos, const Vec3& threatPos, float radius, Vec3& outCover) const;
    int itemIndexFromUserData(uint64_t ud) const;
    uint64_t itemKeyFromUserData(uint64_t ud) const;
    uint32_t convertItem(uint64_t key, Destruction& dest, Physics& phys,
                         const Vec3& vel, const Vec3& angVel, int maxDynBodies);

    // Phase 7 live load helper: applies furnished mass of a building to its StructuralManager graph.
    float buildingFurnitureMassKg(uint32_t buildingId) const;
    void applyLiveLoadToStructure(uint32_t buildingId, StructuralManager& sm) const;

    // Sparse per-map persistence (world_save/<map_id>/interiors.bin).
    bool saveDeltas(const std::string& path) const;
    bool loadDeltas(const std::string& path);
    size_t deltaCount() const { return deltas_.size(); }
    void clearDeltas() { deltas_.clear(); }

    // Accessors & stats.
    bool loaded() const { return loaded_; }
    bool usingBaseFallback() const { return usingBaseFallback_; }
    const std::vector<FurnAssetDef>& assets() const { return assets_; }
    const std::vector<FurnVariantDef>& variants() const { return variants_; }
    const std::unordered_map<std::string, RoomRecipe>& recipes() const { return recipes_; }
    const InteriorStats& stats() const { return stats_; }
    void resetFramePeak() { stats_.maxUpdateMs = 0.0f; }
    float effectiveMassKg(int templateId) const;

private:
    struct LoadedFloor {
        int floorIdx = 0;
        int floorY = 0;
        std::vector<uint64_t> itemKeys;
        int generatedCount = 0;
        float totalMassKg = 0.0f;
        Vec3 centerW;
        float radiusM = 4.0f;
        bool wallsBuilt = false;
    };
    struct LoadedBuilding {
        uint32_t buildingId = 0;
        std::vector<int> floorYs;
        std::unordered_map<int, LoadedFloor> floors;
        bool floorsScanned = false;
        int lastDetail = -1;
        bool lastWalls = false;
    };

    bool parseRuntimeCatalog(const std::string& jsonPath);
    VoxelGrid templateGrid(int tid) const;
    JPH::ShapeRefC ensureShape(int tid);
    Vec3 itemOrigin(const FurnItem& it, Quat& rot) const;
    Mat4 itemModel(const FurnItem& it) const;
    bool scanBuildingFloors(const world::Building& b, VoxelWorld& vw, std::vector<int>& outFloors) const;
    int furnishFloor(const world::Building& b, LoadedBuilding& lb, int floorIdx, VoxelWorld& vw,
                     Destruction* dest, Physics* phys, const InteriorBudget& bud, bool buildWalls);
    void unloadBuilding(uint32_t buildingId, Physics& phys);
    void unloadFloor(LoadedBuilding& lb, int floorIdx, Physics& phys);
    void buildVirtualPartitionWalls(const world::Building& b, const std::vector<DetectedRoom>& zones,
                                    int floorY, int clear, VoxelWorld& vw);
    void updateFire(float dt, Destruction& dest, Physics& phys);
    void checkSupportLoss(VoxelWorld& vw, Destruction& dest, Physics& phys, int maxDynBodies);
    void shatterItemToDebris(const FurnItem& fi, const Vec3& impulseOrigin, float speed, Destruction& dest) const;
    int liveDynBodyCount(const Destruction& dest);

    const world::World* w_ = nullptr;
    const MaterialTables* mt_ = nullptr;
    bool loaded_ = false;
    bool usingBaseFallback_ = false;

    std::vector<world::PropTemplate> templates_;
    std::vector<FurnAssetDef> assets_;
    std::vector<FurnVariantDef> variants_;
    std::unordered_map<std::string, int> assetById_;
    std::unordered_map<std::string, RoomRecipe> recipes_;

    std::vector<MeshData> meshes_;
    std::vector<uint8_t> meshBuilt_;
    std::vector<JPH::ShapeRefC> shapes_;
    uint32_t meshGen_ = 1;

    // 2D spatial hash of furnishable buildings (64 m cells)
    std::unordered_map<uint64_t, std::vector<uint32_t>> bldGrid_;
    std::unordered_map<uint32_t, size_t> bldIndexById_;

    std::unordered_map<uint32_t, LoadedBuilding> loadedBuildings_;
    std::unordered_map<uint64_t, FurnItem> items_;
    std::vector<uint64_t> itemKeyList_;        // dense index for BodyTag::Furniture userData
    std::unordered_map<uint64_t, uint32_t> keyToDense_;
    std::unordered_map<uint64_t, FurnDelta> deltas_;

    float fireAccum_ = 0.0f;
    float supportAccum_ = 0.0f;
    std::vector<uint32_t> liveDynBodies_;
    int lastDetailSetting_ = -1;
    int lastWallsSetting_ = -1;
    InteriorStats stats_;
};

}  // namespace ag
