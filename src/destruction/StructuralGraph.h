// Phase 7: Structural Realism — lazy per-building load-bearing graph, top-down
// load propagation, pre-failure buildup, pancake collapse, toppling & bending
// fracture, extra live-load interface, silent reload re-evaluation, and debug view.
#pragma once

#include <array>

#include <atomic>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Jobs.h"
#include "core/Math.h"
#include "core/Settings.h"
#include "destruction/BodyBuild.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

enum class ElemKind : uint8_t {
    Column = 0,
    Wall = 1,
    Slab = 2,
    Beam = 3,
    Roof = 4
};

enum class ElemState : uint8_t {
    Intact = 0,
    PreFailing = 1,
    Failed = 2
};

struct StructMatSpec {
    bool loadBearing = false;
    float compressivePa = 0.0f;   // compressive capacity (N/m^2)
    float tensilePa = 0.0f;       // bending / tensile capacity (N/m^2)
    float punchingPa = 0.0f;      // slab impact punching capacity (N/m^2)
    float maxSpanM = 0.0f;        // allowable simply-supported free span at 0.25 m thickness
    float maxCantileverM = 0.0f;  // allowable cantilever overhang at 0.25 m thickness
    float crushEnergyPerM3 = 0.0f; // energy (J/m^3) required to crush this material
    float shearPa = 0.0f;         // shear strength (N/m^2): slab / beam end shear, wall racking
    float youngsPa = 0.0f;        // Young's modulus (N/m^2): sets how much of a load a stiffer member attracts
    float connectionPa = 0.0f;    // strength of a joint of this material between members (N/m^2 of contact area): ties, anchors, mortar, welds
};

const StructMatSpec& structuralMaterialSpec(uint8_t matId);
float materialCrushEnergyPerM3(uint8_t matId);

struct StructEdge {
    int to = -1;
    float contactAreaM2 = 0.0f;   // touching voxel faces * VS^2
    bool downward = false;        // true if `to` supports this element from below
    float loadN = 0.0f;           // load this joint passed on in the last solve (Newtons)
    float capN = 0.0f;            // what the joint can carry (contact area x joint strength, reduced by damage)
    bool broken = false;          // the joint has let go: no load path through it any more
};

struct StructElement {
    int id = 0;
    ElemKind kind = ElemKind::Column;
    ElemState state = ElemState::Intact;
    uint8_t dominantMat = 0;
    int floorIdx = 0;
    int bandY0 = 0;               // world voxel Y of the vertical band (storey slice) the element belongs to
    int minV[3] = {0, 0, 0};      // inclusive world voxel bounds
    int maxV[3] = {0, 0, 0};      // exclusive world voxel bounds
    Vec3 centerW;                 // world metres
    int voxelCount = 0;
    float crossAreaM2 = 0.0f;     // horizontal cross-section (columns/walls) or plan area (slabs)
    float thicknessM = 0.125f;
    float selfMassKg = 0.0f;
    float deadLoadN = 0.0f;       // self + attributed non-structural mass (Newtons)
    float liveLoadN = 0.0f;       // extra live load from props/vehicles/debris (Newtons)
    float totalLoadN = 0.0f;      // propagated load including everything above (Newtons)
    float capacityN = 1.0f;       // compression / support capacity (Newtons)
    float baseCapacityN = 1.0f;   // original intact capacity (prevents compounding degradation)
    int initialAliveSamples = 0;  // intact load-bearing sample count at build time
    int initialMinSlice = 0;      // minimum intact horizontal cross-section sample count (for cut detection)
    uint32_t liveRowMask = 0;     // which sample rows held load-bearing material as built (a window band across a wall is empty by design, not damage)
    float punchingCapJ = 1.0f;    // slab impact punching energy capacity (Joules)
    float bendingCapNm = 1.0f;    // bending moment capacity (N*m)
    float maxSpanM = 8.0f;        // allowable unsupported span
    float currentSpanM = 0.0f;    // estimated current unsupported span
    float utilization = 0.0f;     // totalLoadN / capacityN
    float safetyFactor = 99.0f;   // capacityN / max(1, totalLoadN)
    float shearCapN = 1.0f;       // end-shear capacity of a slab / beam / roof (Newtons)
    float shearSF = 99.0f;        // shear capacity over the shear actually demanded
    float jointSF = 99.0f;        // weakest tie to a neighbour: joint capacity over the load it passes on
    float damage = 0.0f;          // accumulated mechanical damage 0..1 (impacts, sustained overload): capacity x (1 - damage)
    float residual = 1.0f;        // remaining fraction of the original capacity (voxel loss and damage together)
    float stiffness = 1.0f;       // relative axial stiffness (E A / L, normalised to the building's mean)
    float variation = 1.0f;       // deterministic per-element variation [0.92..1.08]
    bool grounded = false;        // touches foundation or terrain directly
    bool hasGroundPath = true;    // reachable from a grounded element
    bool isCantilever = false;    // balcony / overhang outside main support footprint
    bool hasRebar = false;        // contains reinforced concrete or steel
    float preFailTimer = 0.0f;    // countdown during PreFailing (0.3..2.0 s)
    float creakAccum = 0.0f;
    std::vector<StructEdge> edges;
};

struct StructuralFailRequest {
    uint32_t buildingId = 0;
    int elemId = -1;
    int minV[3] = {0, 0, 0};
    int maxV[3] = {0, 0, 0};
    Vec3 centerW;
    bool topple = false;
    Vec3 toppleDir;
    bool silent = false;
    // Global failure of a whole block (elemId -1): `drop` falls straight onto the storey below,
    // `topple` turns about the hinge line through `pivot` (the edge of the remaining supports).
    bool drop = false;
    bool hasPivot = false;
    Vec3 pivot;
    float massKg = 0.0f;
    Vec3 initVel;                 // initial velocity of the detached piece (pancake impulse transfer)
    // Global failure: the world-voxel xz rectangles (x0, z0, x1, z1, exclusive max) of the storey's supports that
    // still stand on the ground. A segmented collapse joins the block to the static world only over these.
    std::vector<std::array<int, 4>> supports;
};

struct BuildingStructure {
    uint32_t buildingId = 0;
    uint8_t kind = 0;
    int qualityBuilt = 1;         // 1=Low, 2=Medium, 3=High
    int32_t aabbMin[3] = {0, 0, 0};
    int32_t aabbMax[3] = {0, 0, 0};
    int floorCount = 0;
    std::vector<int> floorYs;     // world voxel Y of each detected floor slab
    std::vector<StructElement> elements;
    float totalMassKg = 0.0f;
    float minSafetyFactor = 99.0f;
    int intactCount = 0;
    int preFailingCount = 0;
    int failedCount = 0;
    bool dirty = false;
    bool voxelsDamaged = false;
    bool silentMode = false;      // reload re-evaluation without spectacle
    bool toppleTriggered = false;
    Vec3 toppleDir;
    int toppleCutY = 0;
    float lastTouchedTime = 0.0f;
    float creepTimer = 0.0f;      // time since the loads were last re-solved for creep damage
    // Per storey band of the intact building: the load and moment its load paths miss against the
    // weight really above it (as a fraction and an eccentricity). The members were sized for the
    // intact state, so only the change since then is redistributed.
    struct BandRef { int floorIdx = 0, bandY0 = 0; Vec3 ecc; float dw = 0.0f; };
    std::vector<BandRef> designEcc;
    bool designEccSet = false;
    float maxExcessEccM = 0.0f;   // largest eccentricity change found by the last solve (m)
    float overturnRatio = 0.0f;   // overturning / restoring moment of the most critical storey (>1 tips)
    // Global failure (topple / drop) armed: the building groans for a moment, then lets go.
    bool collapseArmed = false;
    float collapseTimer = 0.0f;
    float groanAccum = 0.0f;
    float creakCooldown = 0.0f;
    StructuralFailRequest pendingCollapse;
};

// Weak joint inside a large falling/toppling VoxelBody for mid-air bending
// fracture and impact splitting (glass shatters first, facades peel, floors snap).
struct FractureJoint {
    int axis = 1;                 // 1 = horizontal floor joint (Y), 0/2 = vertical facade seam
    int sliceCoord = 0;           // grid-local voxel coordinate
    float strengthNm = 1e6f;      // bending moment capacity (N*m)
    float impulseCapNs = 5e4f;    // impact impulse capacity (N*s)
    bool broken = false;
};

struct BodyFractureGraph {
    std::vector<FractureJoint> joints;
    bool isToppling = false;
    Vec3 toppleAxis;              // world-space horizontal tipping axis
    float initialMassKg = 0.0f;
    float heightM = 1.0f;
};


struct StructuralPreFailFx {
    Vec3 pos;
    Vec3 halfExt;
    float urgency = 0.5f;         // 0..1 as preFailTimer approaches 0
    bool creakSound = false;
    bool groan = false;           // whole-building groan: a storey about to give way / a lean
    float massKg = 0.0f;          // mass involved (the groan's weight, the rumble)
};

struct StructuralStats {
    int activeGraphs = 0;
    int totalElements = 0;
    int preFailingElements = 0;
    int failedElements = 0;
    int pendingBuilds = 0;
    float solveMsThisFrame = 0.0f;
    float maxSolveMs = 0.0f;
    int pancakeBreaks = 0;
    int toppleEvents = 0;
    int bendingSnaps = 0;
    int dropEvents = 0;
    int creakEvents = 0;
    int groanEvents = 0;
    int slabImpactChecks = 0;
    int jointsBroken = 0;         // joints between members that let go (cumulative)
    int creepFailures = 0;        // members that failed after sustained overload had worn their capacity down
    float maxExcessEccM = 0.0f;
};

struct DebugStructureInfo {
    bool valid = false;
    uint32_t buildingId = 0;
    uint8_t kind = 0;
    float massTonnes = 0.0f;
    int elemCount = 0;
    int failingCount = 0;
    int groundedCount = 0;
    int unsupportedCount = 0;
    float maxUtilization = 0.0f;
    float minSafetyFactor = 99.0f;
    bool collapseArmed = false;
    bool toppleTriggered = false;
    float collapseTimer = 0.0f;
};

class StructuralManager {
public:
    StructuralManager(VoxelWorld& world, TerrainSystem& terrain, JobPool& jobs, const MaterialTables& mt, const Settings& settings);
    ~StructuralManager();

    // Notify that world voxels in [minV, maxV] were carved/destroyed.
    void ensureBuiltBeforeDamage(int minX, int minZ, int maxX, int maxZ);
    void onWorldDamaged(int minX, int minY, int minZ, int maxX, int maxY, int maxZ, bool silent = false);
    // Notify that a region with stored edits reloaded: re-evaluate silently without spectacle.
    void onRegionReloadedEdited(int rx, int rz);
    // Deterministic run: the re-solve time slice is unbounded (bit-exact comparisons in tests).
    void setDeterministic(bool on) { deterministic_ = on; }

    // Extra live load interface (props, vehicles, resting debris on slabs).
    void clearLiveLoads();
    void addLiveLoad(const Vec3& worldPos, float radiusM, float massKg);

    // Pancake collapse check: falling mass hits a slab at worldPos.
    // Returns true if the slab's punching/bending capacity is exceeded and outputs the slab's voxel AABB.
    // On success outSlabMassKg is the slab's mass and outAbsorbedJ the energy its failure absorbed
    // (the caller conserves momentum: the falling mass and the slab continue together).
    // A mass strikes the structure at worldPos with energyJ: the member under it takes damage in proportion to what it can absorb
    // (a hit that does not break it still weakens it; repeated blows add up). Returns the damage added (0..1) to the struck member.
    float applyImpactDamage(const Vec3& worldPos, float energyJ, float radiusM);
    bool evaluateSlabImpact(const Vec3& worldPos, float fallingMassKg, float impactSpeedMs,
                            int outMinV[3], int outMaxV[3], uint32_t& outBuildingId,
                            float* outSlabMassKg = nullptr, float* outAbsorbedJ = nullptr);

    // Step lazy builds, incremental top-down load solver, pre-failure timers, and failure queue.
    void update(float dt, std::vector<StructuralFailRequest>& outFails, std::vector<StructuralPreFailFx>& outPreFx);

    // Synchronous build + solve of one building (for structtest & certification).
    BuildingStructure* buildAndSolveSync(uint32_t buildingId, int qualityOverride = -1);
    void resolveDirtySync(uint32_t buildingId);

    // Build a fracture graph for a newly detached large VoxelBody.
    static BodyFractureGraph buildBodyFractureGraph(const VoxelGrid& grid, const MaterialTables& mt,
                                                    const MassInfo& mass, bool isToppling, const Vec3& toppleDir);

    // Query building at a world position (for F5 Structure View or tests).
    int findBuildingAt(const Vec3& worldPos, float searchRadiusM = 4.0f) const;
    const BuildingStructure* getGraph(uint32_t buildingId) const;
    BuildingStructure* ensureGraphSync(uint32_t buildingId);

    // Debug Structure View helper: returns stats for the nearest inspected building.
    DebugStructureInfo inspectBuilding(const Vec3& camPos, const Vec3& camDir, float maxDistM = 120.0f);

    bool idle() const;
    // Drops the graphs of the buildings in a voxel box (they rebuild from the restored voxels).
    void forgetArea(int minX, int minZ, int maxX, int maxZ);
    uint32_t registerRuntimeBuilding(int minVX, int minVY, int minVZ, int maxVX, int maxVY, int maxVZ, uint8_t kind = 1, int floors = 2);
    const StructuralStats& stats() const { return stats_; }
    StructuralStats& statsMut() { return stats_; }
    void resetStats() { stats_.maxSolveMs = 0.0f; }

    static const char* buildingKindName(uint8_t kind);
    // A global failure is handed over at once (no seconds of groaning first): the segmented collapse needs the
    // time it takes to build its assembly, and that is the only pause there is. Off = the old 0.4..0.9 s.
    bool immediateCollapse = false;

private:
    bool deterministic_ = false;
    float creakGlobalCooldown_ = 0.0f;   // creaks city-wide: at most ~6 a second
    void buildSpatialIndex();
    void gatherBuildingsInBox(int minX, int minZ, int maxX, int maxZ, std::vector<uint32_t>& outIds) const;
    std::unique_ptr<BuildingStructure> buildGraphForBuilding(const world::Building& b, int quality) const;
    void refreshDamageAndSolve(BuildingStructure& bs, bool silent, std::vector<StructuralFailRequest>& outFails);
    void solveLoads(BuildingStructure& bs) const;
    void checkToppling(BuildingStructure& bs, std::vector<StructuralFailRequest>& outFails);
    void integrateBuiltGraphs();

    VoxelWorld& world_;
    TerrainSystem& terrain_;
    JobPool& jobs_;
    const MaterialTables& mt_;
    const Settings& settings_;

    // 2D spatial hash (64 m cells) of world::Building indices (built once in O(N), ~0.5 ms)
    std::unordered_map<uint64_t, std::vector<uint32_t>> bldGrid_;
    std::unordered_map<uint32_t, size_t> bldIndexById_;
    std::vector<world::Building> runtimeBuildings_;
    const world::Building* lookupBuilding(uint32_t id) const;

    // Active lazily-built building graphs
    std::unordered_map<uint32_t, std::unique_ptr<BuildingStructure>> graphs_;
    std::unordered_set<uint32_t> buildingInFlight_;
    std::vector<uint32_t> dirtyQueue_;

    struct BuildResult {
        uint32_t buildingId = 0;
        bool silent = false;
        std::unique_ptr<BuildingStructure> graph;
    };
    SafeQueue<BuildResult> buildDone_;
    std::shared_ptr<std::atomic<int>> inFlightCount_;
    std::shared_ptr<std::atomic<bool>> alive_;

    float time_ = 0.0f;
    StructuralStats stats_;
};

}  // namespace ag
