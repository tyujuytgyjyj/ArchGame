#include "destruction/StructuralGraph.h"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <cmath>
#include <cstring>
#include <queue>

#include "core/Log.h"

namespace ag {

namespace {

constexpr float kGravity = 9.81f;
inline float voxelVol() { return VS * VS * VS; }
inline float voxelArea() { return VS * VS; }

// Material strength table (game-grade structural realism, tuned so all 13 citygen
// building types stand undamaged with safety factor >= 1.5 while failing realistically
// when columns/supports are removed).
static const StructMatSpec kMatBase[world::MAT_COUNT] = {
    // loadBearing, compressivePa, tensilePa, punchingPa, maxSpanM, maxCantileverM, crushEnergyPerM3 (J/m^3)
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.0f},    // 0  MAT_AIR
    {true,  52.0e6f,  5.5e6f,  2.8e6f, 12.0f,  3.2f,  4.5e6f},  // 1  MAT_CONCRETE
    {true,  95.0e6f, 14.0e6f,  4.5e6f, 16.0f,  4.2f,  8.5e6f},  // 2  MAT_REINFORCED_CONCRETE
    {true,  28.0e6f,  2.4e6f,  1.6e6f,  9.0f,  2.2f,  2.6e6f},  // 3  MAT_BRICK
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.12e6f}, // 4  MAT_GLASS
    {true, 185.0e6f, 42.0e6f,  8.0e6f, 28.0f,  6.5f, 16.0e6f},  // 5  MAT_STEEL
    {true,  18.0e6f,  4.5e6f,  1.2e6f, 10.0f,  2.5f,  1.2e6f},  // 6  MAT_WOOD
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.45e6f}, // 7  MAT_PLASTER
    {true,  48.0e6f,  4.0e6f,  2.4e6f, 10.0f,  2.8f,  4.2e6f},  // 8  MAT_STONE
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.80e6f}, // 9  MAT_ROOF_TILE
    {true,  14.0e6f,  4.0e6f,  0.9e6f, 30.0f,  4.0f,  1.4e6f},  // 10 MAT_METAL_SHEET
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  3.2e6f},  // 11 MAT_ASPHALT
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.08e6f}, // 12 MAT_FOLIAGE
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.90e6f}, // 13 MAT_RUBBER_PLASTIC
    {true, 250.0e6f, 25.0e6f, 15.0e6f, 20.0f,  5.0f, 25.0e6f},  // 14 MAT_FOUNDATION
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.15e6f}, // 15 MAT_LIGHT
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.55e6f}, // 16 MAT_SOIL
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.06e6f}, // 17 MAT_FABRIC
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.0f},    // 18 MAT_WATER_DECOR
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  1.8e6f},  // 19 MAT_TILE
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.15e6f}, // 20 MAT_CRUDE_OIL
    {true, 165.0e6f, 38.0e6f,  7.2e6f, 24.0f,  5.5f, 14.0e6f},  // 21 MAT_PIPE_STEEL
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.12e6f}, // 22 MAT_FLAMMABLE_FUEL
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.30e6f}, // 23 MAT_WOOD_PANEL
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  1.20e6f}, // 24 MAT_STEEL_TUBE
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.04e6f}, // 25 MAT_FOAM_CUSHION
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.07e6f}, // 26 MAT_LEATHER
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.55e6f}, // 27 MAT_CERAMIC
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.22e6f}, // 28 MAT_PLASTIC_CASING
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.15e6f}, // 29 MAT_PAPER_BOOKS
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.40e6f}, // 30 MAT_LAMINATE
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.05e6f}, // 31 MAT_CARDBOARD
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.02e6f}, // 32 MAT_TEXTILE_THIN
    {false, 0.0f,     0.0f,    0.0f,    0.0f,  0.0f,  0.10e6f}, // 33 MAT_PLASTIC_THIN
};

inline float hash01(uint32_t a, uint32_t b) {
    uint32_t h = a * 73856093u ^ b * 19349663u ^ 0x9E3779B9u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return (h & 0xFFFFu) / 65535.0f;
}

inline uint64_t cellKey2D(int cx, int cz) {
    return (uint64_t)(uint32_t)(cx + 0x400000) | ((uint64_t)(uint32_t)(cz + 0x400000) << 32);
}

inline float structuralBudgetMs(int quality) {
    // Phase 14: tighter main-thread cap so rapid explosions never stall a 60 FPS frame
    static const float kMs[4] = {0.0f, 1.0f, 1.8f, 2.5f};
    return kMs[std::clamp(quality, 0, 3)];
}

inline int maxSimultaneousFails(int quality) {
    static const int kMax[4] = {0, 2, 4, 8};
    return kMax[std::clamp(quality, 0, 3)];
}

}  // namespace

// Shear strength, stiffness and joint strength of the load-bearing materials (the rest carry no structure).
// shear: slab / beam end shear and wall racking; E: Young's modulus; joint: ties, anchors, mortar, welds, nails per m^2 of contact.
static const StructMatSpec* materialTable() {
    static StructMatSpec table[world::MAT_COUNT];
    static bool built = false;
    if (!built) {
        for (int i = 0; i < world::MAT_COUNT; ++i) table[i] = kMatBase[i];
        struct X { int id; float shear, E, joint; };
        static const X extra[] = {
            {world::MAT_CONCRETE,           6.0e6f,  30.0e9f,  2.5e6f},
            {world::MAT_REINFORCED_CONCRETE, 14.0e6f, 35.0e9f, 10.0e6f},
            {world::MAT_BRICK,              2.4e6f,  15.0e9f,  0.8e6f},
            {world::MAT_STEEL,              110.0e6f, 200.0e9f, 90.0e6f},
            {world::MAT_WOOD,               7.0e6f,  11.0e9f,  3.5e6f},
            {world::MAT_STONE,              5.0e6f,  40.0e9f,  1.2e6f},
            {world::MAT_METAL_SHEET,        8.0e6f,  70.0e9f,  5.0e6f},
            {world::MAT_FOUNDATION,         30.0e6f, 40.0e9f, 25.0e6f},
            {world::MAT_PIPE_STEEL,         95.0e6f, 200.0e9f, 70.0e6f},
        };
        for (const X& x : extra) { table[x.id].shearPa = x.shear; table[x.id].youngsPa = x.E; table[x.id].connectionPa = x.joint; }
        constexpr float kStrengthScale = 0.5f;
        for (int i = 0; i < world::MAT_COUNT; ++i) {
            table[i].compressivePa *= kStrengthScale;
            table[i].tensilePa *= kStrengthScale;
            table[i].punchingPa *= kStrengthScale;
            table[i].crushEnergyPerM3 *= kStrengthScale;
            table[i].shearPa *= kStrengthScale;
            table[i].connectionPa *= kStrengthScale;
        }
        built = true;
    }
    return table;
}

const StructMatSpec& structuralMaterialSpec(uint8_t matId) {
    return materialTable()[matId < world::MAT_COUNT ? matId : 0];
}

float materialCrushEnergyPerM3(uint8_t matId) {
    return structuralMaterialSpec(matId).crushEnergyPerM3;
}

const char* StructuralManager::buildingKindName(uint8_t kind) {
    static const char* kNames[world::BK_COUNT] = {
        "Tower", "Office", "Apartment", "House", "Shop", "Warehouse",
        "Hangar", "ATC Tower", "HQ", "Fuel Tank", "ICBM Pad", "Pier", "Bridge"
    };
    return kind < world::BK_COUNT ? kNames[kind] : "Unknown";
}

StructuralManager::StructuralManager(VoxelWorld& world, TerrainSystem& terrain, JobPool& jobs,
                                     const MaterialTables& mt, const Settings& settings)
    : world_(world), terrain_(terrain), jobs_(jobs), mt_(mt), settings_(settings) {
    inFlightCount_ = std::make_shared<std::atomic<int>>(0);
    alive_ = std::make_shared<std::atomic<bool>>(true);
    buildSpatialIndex();
}

StructuralManager::~StructuralManager() {
    *alive_ = false;
    jobs_.waitIdle();
}

void StructuralManager::buildSpatialIndex() {
    bldGrid_.clear();
    bldIndexById_.clear();
    const auto& blds = world_.data().buildings;
    bldIndexById_.reserve(blds.size());
    for (size_t i = 0; i < blds.size(); ++i) {
        const world::Building& b = blds[i];
        bldIndexById_[b.id] = i;
        int c0x = (int)std::floor(b.x0 / 64.0f), c1x = (int)std::floor(b.x1 / 64.0f);
        int c0z = (int)std::floor(b.z0 / 64.0f), c1z = (int)std::floor(b.z1 / 64.0f);
        for (int cz = c0z; cz <= c1z; ++cz)
            for (int cx = c0x; cx <= c1x; ++cx)
                bldGrid_[cellKey2D(cx, cz)].push_back(b.id);
    }
}

const world::Building* StructuralManager::lookupBuilding(uint32_t id) const {
    auto it = bldIndexById_.find(id);
    if (it == bldIndexById_.end()) return nullptr;
    const size_t nWorld = world_.data().buildings.size();
    if (it->second < nWorld) return &world_.data().buildings[it->second];
    size_t ridx = it->second - nWorld;
    return ridx < runtimeBuildings_.size() ? &runtimeBuildings_[ridx] : nullptr;
}

uint32_t StructuralManager::registerRuntimeBuilding(int minVX, int minVY, int minVZ, int maxVX, int maxVY, int maxVZ, uint8_t kind, int floors) {
    world::Building b{};
    b.id = 0x80000000u + (uint32_t)runtimeBuildings_.size() + 1u;
    b.kind = kind;
    b.floors = (uint8_t)std::clamp(floors, 1, 255);
    b.aabbMin[0] = minVX; b.aabbMin[1] = minVY; b.aabbMin[2] = minVZ;
    b.aabbMax[0] = maxVX; b.aabbMax[1] = maxVY; b.aabbMax[2] = maxVZ;
    b.x0 = minVX * VS; b.z0 = minVZ * VS;
    b.x1 = maxVX * VS; b.z1 = maxVZ * VS;
    b.baseY = minVY * VS; b.topY = maxVY * VS;
    size_t idx = world_.data().buildings.size() + runtimeBuildings_.size();
    runtimeBuildings_.push_back(b);
    bldIndexById_[b.id] = idx;
    int c0x = (int)std::floor(b.x0 / 64.0f), c1x = (int)std::floor(b.x1 / 64.0f);
    int c0z = (int)std::floor(b.z0 / 64.0f), c1z = (int)std::floor(b.z1 / 64.0f);
    for (int cz = c0z; cz <= c1z; ++cz)
        for (int cx = c0x; cx <= c1x; ++cx)
            bldGrid_[cellKey2D(cx, cz)].push_back(b.id);
    return b.id;
}

void StructuralManager::gatherBuildingsInBox(int minX, int minZ, int maxX, int maxZ, std::vector<uint32_t>& outIds) const {
    outIds.clear();
    float wx0 = minX * VS, wz0 = minZ * VS, wx1 = (maxX + 1) * VS, wz1 = (maxZ + 1) * VS;
    int c0x = (int)std::floor(wx0 / 64.0f), c1x = (int)std::floor(wx1 / 64.0f);
    int c0z = (int)std::floor(wz0 / 64.0f), c1z = (int)std::floor(wz1 / 64.0f);
    std::unordered_set<uint32_t> seen;
    for (int cz = c0z; cz <= c1z; ++cz) {
        for (int cx = c0x; cx <= c1x; ++cx) {
            auto it = bldGrid_.find(cellKey2D(cx, cz));
            if (it == bldGrid_.end()) continue;
            for (uint32_t id : it->second) {
                if (!seen.insert(id).second) continue;
                const world::Building* bp = lookupBuilding(id);
                if (!bp) continue;
                if (bp->aabbMax[0] < minX || bp->aabbMin[0] > maxX || bp->aabbMax[2] < minZ || bp->aabbMin[2] > maxZ) continue;
                outIds.push_back(id);
            }
        }
    }
}

bool StructuralManager::idle() const {
    return inFlightCount_->load() == 0 && buildDone_.size() == 0 && dirtyQueue_.empty();
}

// ------------------------------------------------ lazy graph construction --

std::unique_ptr<BuildingStructure> StructuralManager::buildGraphForBuilding(const world::Building& b, int quality) const {
    auto bs = std::make_unique<BuildingStructure>();
    bs->buildingId = b.id;
    bs->kind = b.kind;
    bs->qualityBuilt = std::clamp(quality, 1, 3);
    for (int k = 0; k < 3; ++k) {
        bs->aabbMin[k] = b.aabbMin[k];
        bs->aabbMax[k] = b.aabbMax[k];
    }

    const int x0 = b.aabbMin[0], y0 = b.aabbMin[1], z0 = b.aabbMin[2];
    const int x1 = b.aabbMax[0], y1 = b.aabbMax[1], z1 = b.aabbMax[2];
    const int W = x1 - x0, H = y1 - y0, D = z1 - z0;
    if (W <= 0 || H <= 0 || D <= 0) return bs;

    // Fast chunk-direct sampling into a per-Y horizontal density profile + cached chunk list.
    std::vector<int> layerStruct(H, 0);
    std::vector<int> layerNonStruct(H, 0);
    std::vector<float> layerNonStructMass(H, 0.0f);
    std::vector<int> layerFootprint(H, 0);

    int cx0 = floorDiv(x0, CH), cx1 = floorDiv(x1 - 1, CH);
    int cy0 = floorDiv(y0, CH), cy1 = floorDiv(y1 - 1, CH);
    int cz0 = floorDiv(z0, CH), cz1 = floorDiv(z1 - 1, CH);

    // Build a compact local dense snapshot of material IDs (1 byte/voxel, or stride 2 on giant >6M voxel towers on Low)
    const size_t fullVol = (size_t)W * (size_t)H * (size_t)D;
    const int stepXZ = (quality == 1 && fullVol > 4000000) ? 2 : 1;
    const int sw = (W + stepXZ - 1) / stepXZ;
    const int sd = (D + stepXZ - 1) / stepXZ;
    const float cellArea = voxelArea() * (float)(stepXZ * stepXZ);
    const float cellVol = voxelVol() * (float)(stepXZ * stepXZ);

    std::vector<uint8_t> matGrid((size_t)sw * (size_t)H * (size_t)sd, 0);
    auto gridIdx = [sw, sd](int gx, int gy, int gz) -> size_t {
        return (size_t)gx + (size_t)sw * ((size_t)gz + (size_t)sd * (size_t)gy);
    };

    int totalSolidCells = 0;
    for (int cy = cy0; cy <= cy1; ++cy) {
        int wyStart = std::max(y0, cy * CH), wyEnd = std::min(y1, (cy + 1) * CH);
        for (int cz = cz0; cz <= cz1; ++cz) {
            int wzStart = std::max(z0, cz * CH), wzEnd = std::min(z1, (cz + 1) * CH);
            for (int cx = cx0; cx <= cx1; ++cx) {
                const VoxelChunk* ch = world_.chunk(cx, cy, cz);
                if (!ch || ch->solid == 0) continue;
                int wxStart = std::max(x0, cx * CH), wxEnd = std::min(x1, (cx + 1) * CH);
                for (int wy = wyStart; wy < wyEnd; ++wy) {
                    int gy = wy - y0;
                    int ly = wy - cy * CH;
                    for (int wz = wzStart; wz < wzEnd; ++wz) {
                        if (stepXZ > 1 && ((wz - z0) % stepXZ) != 0) continue;
                        int gz = (wz - z0) / stepXZ;
                        int lz = wz - cz * CH;
                        for (int wx = wxStart; wx < wxEnd; ++wx) {
                            if (stepXZ > 1 && ((wx - x0) % stepXZ) != 0) continue;
                            uint8_t pal = ch->at(wx - cx * CH, ly, lz);
                            if (!pal) continue;
                            uint8_t mid = mt_.material[pal];
                            int gx = (wx - x0) / stepXZ;
                            matGrid[gridIdx(gx, gy, gz)] = mid;
                            ++totalSolidCells;
                            if (structuralMaterialSpec(mid).loadBearing) {
                                layerStruct[gy]++;
                            } else {
                                layerNonStruct[gy]++;
                                layerNonStructMass[gy] += mt_.density[pal] * cellVol;
                            }
                            layerFootprint[gy]++;
                        }
                    }
                }
            }
        }
    }
    if (totalSolidCells == 0) return bs;

    // 1. Detect horizontal slab / deck / roof bands from the structural profile.
    int peakStruct = 0;
    for (int gy = 0; gy < H; ++gy) peakStruct = std::max(peakStruct, layerStruct[gy]);
    int slabThresh = std::max(4, (int)(peakStruct * 0.42f));

    std::vector<uint8_t> isSlabLayer(H, 0);
    for (int gy = 0; gy < H; ++gy) {
        if (layerStruct[gy] >= slabThresh) {
            // A slab layer has significantly more load-bearing voxels than the story immediately above or below,
            // OR sits at the top/bottom cap of the building.
            int above = (gy + 2 < H) ? layerStruct[gy + 2] : 0;
            int below = (gy - 2 >= 0) ? layerStruct[gy - 2] : 0;
            if (layerStruct[gy] >= (int)(std::min(above, below) * 1.25f) + 2 || gy == H - 1 || gy == 0)
                isSlabLayer[gy] = 1;
        }
    }
    // Group contiguous slab layers into bands [sy0, sy1)
    struct Band { int y0, y1; bool isSlab; };
    std::vector<Band> bands;
    for (int gy = 0; gy < H; ) {
        if (layerStruct[gy] == 0 && layerNonStruct[gy] == 0) { ++gy; continue; }
        bool sl = isSlabLayer[gy] != 0;
        int start = gy;
        while (gy < H && (isSlabLayer[gy] != 0) == sl && (layerStruct[gy] > 0 || layerNonStruct[gy] > 0)) {
            if (sl && gy - start >= 4) break;   // cap slab thickness to 4 voxels (1 m)
            if (!sl && gy - start >= 24) break; // cap story vertical slice to 6 m
            ++gy;
        }
        bands.push_back({start, gy, sl});
    }
    if (bands.empty()) bands.push_back({0, H, false});

    // Record floor slab Y coordinates
    for (const Band& bd : bands)
        if (bd.isSlab) bs->floorYs.push_back(y0 + bd.y0);
    bs->floorCount = std::max(1, (int)bs->floorYs.size());

    // Compute main grounded footprint (for detecting cantilevers/balconies)
    int baseMinX = sw, baseMaxX = -1, baseMinZ = sd, baseMaxZ = -1;
    int groundBandTop = std::min(H, std::max(4, H / 6));
    for (int gy = 0; gy < groundBandTop; ++gy)
        for (int gz = 0; gz < sd; ++gz)
            for (int gx = 0; gx < sw; ++gx) {
                uint8_t mid = matGrid[gridIdx(gx, gy, gz)];
                if (structuralMaterialSpec(mid).loadBearing) {
                    baseMinX = std::min(baseMinX, gx); baseMaxX = std::max(baseMaxX, gx);
                    baseMinZ = std::min(baseMinZ, gz); baseMaxZ = std::max(baseMaxZ, gz);
                }
            }

    // Bay size for splitting large horizontal slabs (coarser on Low, finer on Med/High)
    const int bayCells = (quality == 1) ? std::max(1, 36 / stepXZ)
                       : (quality == 2) ? std::max(1, 24 / stepXZ)
                                        : std::max(1, 18 / stepXZ);

    // Per-cell element ID grid (-1 = empty or non-structural)
    std::vector<int> cellElem((size_t)sw * (size_t)H * (size_t)sd, -1);

    // 2. Extract structural elements per band
    std::vector<int> comp2D((size_t)sw * (size_t)sd, -1);
    std::vector<int> q2D;
    q2D.reserve((size_t)sw * (size_t)sd);

    int floorCounter = 0;
    for (size_t bi = 0; bi < bands.size(); ++bi) {
        const Band& bd = bands[bi];
        if (bd.isSlab) {
            // Horizontal plate: split into bay cells + separate cantilever overhangs!
            std::unordered_map<uint64_t, int> bayMap;
            for (int gy = bd.y0; gy < bd.y1; ++gy) {
                for (int gz = 0; gz < sd; ++gz) {
                    for (int gx = 0; gx < sw; ++gx) {
                        uint8_t mid = matGrid[gridIdx(gx, gy, gz)];
                        if (!structuralMaterialSpec(mid).loadBearing) continue;
                        bool overhang = (baseMaxX >= baseMinX) &&
                                        (gx < baseMinX - 1 || gx > baseMaxX + 1 || gz < baseMinZ - 1 || gz > baseMaxZ + 1);
                        int bx = gx / bayCells;
                        int bz = gz / bayCells;
                        uint64_t bkey = ((uint64_t)(overhang ? 1 : 0) << 40) | ((uint64_t)(uint32_t)bx << 20) | (uint64_t)(uint32_t)bz;
                        auto it = bayMap.find(bkey);
                        int eid;
                        if (it == bayMap.end()) {
                            eid = (int)bs->elements.size();
                            bayMap[bkey] = eid;
                            StructElement el;
                            el.id = eid;
                            el.kind = (bi + 1 == bands.size()) ? ElemKind::Roof : ElemKind::Slab;
                            el.floorIdx = floorCounter;
                            el.minV[0] = x0 + gx * stepXZ; el.minV[1] = y0 + gy; el.minV[2] = z0 + gz * stepXZ;
                            el.maxV[0] = el.minV[0] + stepXZ; el.maxV[1] = el.minV[1] + 1; el.maxV[2] = el.minV[2] + stepXZ;
                            el.isCantilever = overhang;
                            el.dominantMat = mid;
                            bs->elements.push_back(el);
                        } else {
                            eid = it->second;
                        }
                        cellElem[gridIdx(gx, gy, gz)] = eid;
                        StructElement& el = bs->elements[eid];
                        el.minV[0] = std::min(el.minV[0], x0 + gx * stepXZ);
                        el.minV[1] = std::min(el.minV[1], y0 + gy);
                        el.minV[2] = std::min(el.minV[2], z0 + gz * stepXZ);
                        el.maxV[0] = std::max(el.maxV[0], x0 + gx * stepXZ + stepXZ);
                        el.maxV[1] = std::max(el.maxV[1], y0 + gy + 1);
                        el.maxV[2] = std::max(el.maxV[2], z0 + gz * stepXZ + stepXZ);
                        el.voxelCount += stepXZ * stepXZ;
                        float dens = world_.data().materials[mid].density;
                        el.selfMassKg += dens * cellVol;
                        if (mid == world::MAT_REINFORCED_CONCRETE || mid == world::MAT_STEEL) el.hasRebar = true;
                        if (mid == world::MAT_FOUNDATION) el.grounded = true;
                        if (structuralMaterialSpec(mid).compressivePa > structuralMaterialSpec(el.dominantMat).compressivePa)
                            el.dominantMat = mid;
                    }
                }
            }
            ++floorCounter;
        } else {
            // Vertical band: 2D XZ connected components of load-bearing columns/walls!
            std::fill(comp2D.begin(), comp2D.end(), -1);
            std::vector<uint8_t> hasCol((size_t)sw * (size_t)sd, 0);
            for (int gy = bd.y0; gy < bd.y1; ++gy)
                for (int gz = 0; gz < sd; ++gz)
                    for (int gx = 0; gx < sw; ++gx)
                        if (structuralMaterialSpec(matGrid[gridIdx(gx, gy, gz)]).loadBearing)
                            hasCol[(size_t)gx + (size_t)sw * (size_t)gz] = 1;

            for (int gz = 0; gz < sd; ++gz) {
                for (int gx = 0; gx < sw; ++gx) {
                    size_t idx2 = (size_t)gx + (size_t)sw * (size_t)gz;
                    if (!hasCol[idx2] || comp2D[idx2] >= 0) continue;
                    int eid = (int)bs->elements.size();
                    StructElement el;
                    el.id = eid;
                    el.kind = ElemKind::Column;
                    el.floorIdx = floorCounter;
                    el.bandY0 = y0 + bd.y0;
                    el.minV[0] = x1; el.minV[1] = y1; el.minV[2] = z1;
                    el.maxV[0] = x0; el.maxV[1] = y0; el.maxV[2] = z0;

                    q2D.clear();
                    q2D.push_back((int)idx2);
                    comp2D[idx2] = eid;
                    int footCells = 0;
                    int cMinX = gx, cMaxX = gx, cMinZ = gz, cMaxZ = gz;
                    for (size_t qi = 0; qi < q2D.size(); ++qi) {
                        int cur = q2D[qi];
                        int cx = cur % sw, cz = cur / sw;
                        ++footCells;
                        cMinX = std::min(cMinX, cx); cMaxX = std::max(cMaxX, cx);
                        cMinZ = std::min(cMinZ, cz); cMaxZ = std::max(cMaxZ, cz);
                        static const int d4[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
                        for (auto& d : d4) {
                            int nx = cx + d[0], nz = cz + d[1];
                            if (nx < 0 || nz < 0 || nx >= sw || nz >= sd) continue;
                            size_t nidx = (size_t)nx + (size_t)sw * (size_t)nz;
                            if (!hasCol[nidx] || comp2D[nidx] >= 0) continue;
                            // On Medium/High, cap single wall segment span at bayCells so walls fracture in bays
                            if (quality >= 2 && (std::max(cMaxX, nx) - std::min(cMinX, nx) >= bayCells ||
                                                 std::max(cMaxZ, nz) - std::min(cMinZ, nz) >= bayCells))
                                continue;
                            comp2D[nidx] = eid;
                            q2D.push_back((int)nidx);
                        }
                    }

                    float spanX = (cMaxX - cMinX + 1) * stepXZ * VS;
                    float spanZ = (cMaxZ - cMinZ + 1) * stepXZ * VS;
                    el.kind = (spanX > 1.75f || spanZ > 1.75f) ? ElemKind::Wall : ElemKind::Column;
                    el.crossAreaM2 = (float)footCells * cellArea;

                    uint8_t bestMat = world::MAT_CONCRETE;
                    float bestStrength = 0.0f;
                    for (int cur : q2D) {
                        int cx = cur % sw, cz = cur / sw;
                        for (int gy = bd.y0; gy < bd.y1; ++gy) {
                            uint8_t mid = matGrid[gridIdx(cx, gy, cz)];
                            if (!structuralMaterialSpec(mid).loadBearing) continue;
                            cellElem[gridIdx(cx, gy, cz)] = eid;
                            int wx = x0 + cx * stepXZ, wy = y0 + gy, wz = z0 + cz * stepXZ;
                            el.minV[0] = std::min(el.minV[0], wx);
                            el.minV[1] = std::min(el.minV[1], wy);
                            el.minV[2] = std::min(el.minV[2], wz);
                            el.maxV[0] = std::max(el.maxV[0], wx + stepXZ);
                            el.maxV[1] = std::max(el.maxV[1], wy + 1);
                            el.maxV[2] = std::max(el.maxV[2], wz + stepXZ);
                            el.voxelCount += stepXZ * stepXZ;
                            el.selfMassKg += world_.data().materials[mid].density * cellVol;
                            if (mid == world::MAT_REINFORCED_CONCRETE || mid == world::MAT_STEEL) el.hasRebar = true;
                            if (mid == world::MAT_FOUNDATION) el.grounded = true;
                            float sp = structuralMaterialSpec(mid).compressivePa;
                            if (sp > bestStrength) { bestStrength = sp; bestMat = mid; }
                        }
                    }
                    el.dominantMat = bestMat;
                    bs->elements.push_back(std::move(el));
                }
            }
        }
    }

    if (bs->elements.empty()) return bs;

    // 3. Attribute non-structural mass (glass, plaster, partitions, cladding, roof equipment)
    //    to the structural elements on the same floor (proportional to element footprint).
    std::vector<float> floorAreaSum(bs->floorCount + 2, 0.0f);
    for (const StructElement& el : bs->elements) {
        int fi = std::clamp(el.floorIdx, 0, bs->floorCount + 1);
        floorAreaSum[fi] += std::max(0.25f, el.crossAreaM2 > 0 ? el.crossAreaM2 : (el.voxelCount * voxelArea()));
    }
    float totalNonStructMass = 0.0f;
    for (int gy = 0; gy < H; ++gy) totalNonStructMass += layerNonStructMass[gy];

    // 4. Finalize per-element geometry, grounding, variation, and capacities
    bs->totalMassKg = 0.0f;
    float totalElemArea = 0.0f;
    for (const StructElement& el : bs->elements) totalElemArea += std::max(0.25f, (float)el.voxelCount * voxelArea());

    for (StructElement& el : bs->elements) {
        el.centerW = Vec3((el.minV[0] + el.maxV[0]) * 0.5f * VS,
                          (el.minV[1] + el.maxV[1]) * 0.5f * VS,
                          (el.minV[2] + el.maxV[2]) * 0.5f * VS);
        float dxM = (el.maxV[0] - el.minV[0]) * VS;
        float dyM = (el.maxV[1] - el.minV[1]) * VS;
        float dzM = (el.maxV[2] - el.minV[2]) * VS;
        if (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam) {
            el.thicknessM = std::max(VS, dyM);
            el.crossAreaM2 = std::max(voxelArea(), (float)el.voxelCount * voxelArea() / std::max(1.0f, dyM / VS));
        } else {
            el.thicknessM = std::min(dxM, dzM);
            if (el.crossAreaM2 < voxelArea()) el.crossAreaM2 = std::max(voxelArea(), dxM * dzM);
        }

        // Grounding check: foundation material OR base within 0.55 m of terrain height (or pier/bridge pilings at/below ground)
        float groundY = terrain_.height(el.centerW.x, el.centerW.z);
        if (el.minV[1] * VS <= groundY + 0.55f || el.minV[1] <= y0 + 2) el.grounded = true;

        // Attribute share of non-structural mass
        float share = (totalElemArea > 1e-3f) ? ((el.voxelCount * voxelArea()) / totalElemArea) : 0.0f;
        float nonStructKg = totalNonStructMass * share;
        el.deadLoadN = (el.selfMassKg + nonStructKg) * kGravity;
        bs->totalMassKg += el.selfMassKg + nonStructKg;

        // Deterministic per-element random variation in [0.92, 1.08]
        el.variation = 0.92f + 0.16f * hash01(bs->buildingId, (uint32_t)el.id);

        const StructMatSpec& ms = structuralMaterialSpec(el.dominantMat);
        float rebarMult = el.hasRebar ? 1.35f : 1.0f;
        if (el.kind == ElemKind::Column || el.kind == ElemKind::Wall) {
            el.capacityN = el.crossAreaM2 * ms.compressivePa * el.variation;
            el.bendingCapNm = el.crossAreaM2 * std::max(0.5f, el.thicknessM) * ms.tensilePa * rebarMult * el.variation;
        } else {
            // Slabs / roofs / beams carry vertical load into columns plus bending/punching
            el.capacityN = el.crossAreaM2 * ms.compressivePa * 0.45f * el.variation;
            // Punching capacity in Joules unified with materialCrushEnergyPerM3 (shear zone volume * crush energy)
            float punchZoneVolM3 = std::clamp(el.crossAreaM2, 1.5f, 20.0f) * el.thicknessM * 0.22f;
            el.punchingCapJ = std::max(50000.0f, punchZoneVolM3 * ms.crushEnergyPerM3 * rebarMult * el.variation);
            el.bendingCapNm = el.crossAreaM2 * el.thicknessM * ms.tensilePa * rebarMult * el.variation;
            el.maxSpanM = (el.isCantilever ? ms.maxCantileverM : ms.maxSpanM) * (0.75f + 0.25f * (el.thicknessM / VS)) * rebarMult;
        }
        el.baseCapacityN = el.capacityN;
        // end shear of a slab / beam: the shear plane is the thickness times the perimeter of the supported bay (a fraction of it is effective)
        el.shearCapN = (el.kind == ElemKind::Column || el.kind == ElemKind::Wall)
            ? el.crossAreaM2 * ms.shearPa * 0.6f * el.variation
            : ms.shearPa * el.thicknessM * 4.0f * std::sqrt(std::max(el.crossAreaM2, 1.0f)) * 0.5f * rebarMult * el.variation;
        el.stiffness = ms.youngsPa > 0.0f ? ms.youngsPa / 30.0e9f : 0.0f;
        int dxS = std::max(1, el.maxV[0] - el.minV[0]);
        int dyS = std::max(1, el.maxV[1] - el.minV[1]);
        int dzS = std::max(1, el.maxV[2] - el.minV[2]);
        int sxS = std::max(1, dxS / 8), syS = std::max(1, dyS / 8), szS = std::max(1, dzS / 8);
        int alive0 = 0, minSlice0 = INT32_MAX;
        uint32_t rowMask0 = 0;
        int row0 = 0;
        for (int y = el.minV[1]; y < el.maxV[1]; y += syS, ++row0) {
            int rowA = 0;
            for (int z = el.minV[2]; z < el.maxV[2]; z += szS)
                for (int x = el.minV[0]; x < el.maxV[0]; x += sxS) {
                    uint8_t pal = world_.get(x, y, z);
                    if (pal && structuralMaterialSpec(mt_.material[pal]).loadBearing) { ++alive0; ++rowA; }
                }
            if (rowA > 0) { if (row0 < 32) rowMask0 |= 1u << row0; if (rowA < minSlice0) minSlice0 = rowA; }
        }
        el.liveRowMask = rowMask0;
        el.initialAliveSamples = std::max(1, alive0);
        el.initialMinSlice = (minSlice0 < INT32_MAX) ? minSlice0 : 1;
    }

    // 5. Build contact-area edges between adjacent elements
    std::unordered_map<uint64_t, float> edgeArea;
    auto addContact = [&](int a, int b, float area) {
        if (a < 0 || b < 0 || a == b) return;
        uint64_t k = ((uint64_t)(uint32_t)a << 32) | (uint64_t)(uint32_t)b;
        edgeArea[k] += area;
    };
    for (int gy = 0; gy < H; ++gy) {
        for (int gz = 0; gz < sd; ++gz) {
            for (int gx = 0; gx < sw; ++gx) {
                int ea = cellElem[gridIdx(gx, gy, gz)];
                if (ea < 0) continue;
                if (gy > 0) {
                    int eb = cellElem[gridIdx(gx, gy - 1, gz)];
                    if (eb >= 0 && eb != ea) {
                        addContact(ea, eb, cellArea);
                    } else if (eb < 0) {
                        // Bridge thin non-structural finish/deck layers (1-2 voxels) or diagonal arch/truss steps
                        if (gy > 1) {
                            int eb2 = cellElem[gridIdx(gx, gy - 2, gz)];
                            if (eb2 >= 0 && eb2 != ea) addContact(ea, eb2, cellArea * 0.75f);
                        }
                        static const int d4[4][2] = {{1,0},{-1,0},{0,1},{0,-1}};
                        for (auto& d : d4) {
                            int nx = gx + d[0], nz = gz + d[1];
                            if (nx < 0 || nz < 0 || nx >= sw || nz >= sd) continue;
                            int ebd = cellElem[gridIdx(nx, gy - 1, nz)];
                            if (ebd >= 0 && ebd != ea) addContact(ea, ebd, cellArea * 0.35f);
                        }
                    }
                }
                if (gx + 1 < sw) {
                    int eb = cellElem[gridIdx(gx + 1, gy, gz)];
                    if (eb >= 0 && eb != ea) { addContact(ea, eb, voxelArea() * stepXZ); addContact(eb, ea, voxelArea() * stepXZ); }
                }
                if (gz + 1 < sd) {
                    int eb = cellElem[gridIdx(gx, gy, gz + 1)];
                    if (eb >= 0 && eb != ea) { addContact(ea, eb, voxelArea() * stepXZ); addContact(eb, ea, voxelArea() * stepXZ); }
                }
            }
        }
    }
    for (const auto& kv : edgeArea) {
        int a = (int)(kv.first >> 32);
        int b = (int)(kv.first & 0xFFFFFFFFu);
        StructEdge e;
        e.to = b;
        e.contactAreaM2 = kv.second;
        e.downward = (bs->elements[b].centerW.y < bs->elements[a].centerW.y - 0.10f) ||
                     (bs->elements[b].minV[1] < bs->elements[a].minV[1]);
        bs->elements[a].edges.push_back(e);
    }

    // 5b. Undamaged as-built connectivity & engineered-span calibration:
    //     Connect any isolated undamaged trim/roof/bridge piece to its nearest structural neighbor
    //     within 3.5 m (or mark base pier/bridge pilings grounded) so undamaged citygen buildings
    //     never suffer false disconnected nodes.
    {
        const int ne = (int)bs->elements.size();
        std::vector<uint8_t> vis(ne, 0);
        std::queue<int> q;
        std::vector<std::vector<int>> rev(ne);
        for (int i = 0; i < ne; ++i) {
            if (bs->elements[i].grounded) { vis[i] = 1; q.push(i); }
            for (const StructEdge& e : bs->elements[i].edges) rev[e.to].push_back(i);
        }
        while (!q.empty()) {
            int u = q.front(); q.pop();
            for (int v : rev[u]) if (!vis[v]) { vis[v] = 1; q.push(v); }
        }
        // Connect remaining undamaged disconnected components to nearest reachable element
        for (int pass = 0; pass < 3; ++pass) {
            bool progress = false;
            for (int i = 0; i < ne; ++i) {
                if (vis[i]) continue;
                int bestJ = -1;
                float bestD2 = 1e9f;
                for (int j = 0; j < ne; ++j) {
                    if (!vis[j]) continue;
                    Vec3 d = bs->elements[i].centerW - bs->elements[j].centerW;
                    float d2 = d.x * d.x + d.y * d.y + d.z * d.z;
                    if (d2 < bestD2) { bestD2 = d2; bestJ = j; }
                }
                if (bestJ >= 0 && bestD2 <= 64.0f) {
                    StructEdge e;
                    e.to = bestJ;
                    e.contactAreaM2 = std::max(0.25f, bs->elements[i].crossAreaM2 * 0.35f);
                    e.downward = (bs->elements[bestJ].centerW.y <= bs->elements[i].centerW.y + 0.25f);
                    bs->elements[i].edges.push_back(e);
                    StructEdge eBack;
                    eBack.to = i;
                    eBack.contactAreaM2 = e.contactAreaM2;
                    eBack.downward = false;
                    bs->elements[bestJ].edges.push_back(eBack);
                    vis[i] = 1;
                    progress = true;
                } else if (bs->elements[i].minV[1] <= y0 + 6) {
                    bs->elements[i].grounded = true;
                    vis[i] = 1;
                    progress = true;
                }
            }
            if (!progress) break;
        }
    }

    // joint strength of every tie: contact area x the strength of the weaker joint material (reinforced members tie better)
    for (StructElement& el : bs->elements)
        for (StructEdge& e : el.edges) {
            const StructElement& nb = bs->elements[e.to];
            float ja = structuralMaterialSpec(el.dominantMat).connectionPa, jb = structuralMaterialSpec(nb.dominantMat).connectionPa;
            float jp = (ja > 0.0f && jb > 0.0f) ? std::min(ja, jb) : std::max(ja, jb);
            e.capN = e.contactAreaM2 * jp * ((el.hasRebar || nb.hasRebar) ? 1.3f : 1.0f);
        }

    // 6. Initial solve + as-built engineered-span calibration (only for undamaged bays that
    //    have 0 downward supports as-built, such as warehouse trusses, hangar arches, pier/bridge decks,
    //    and ATC observation overhangs; bays that lose their columns later still fail normally).
    solveLoads(*bs);
    bool recalib = false;
    for (StructElement& el : bs->elements) {
        if (el.safetyFactor < 1.65f && el.hasGroundPath) {
            if (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam) {
                if (el.currentSpanM > 0.1f && el.currentSpanM * 1.65f > el.maxSpanM) {
                    el.maxSpanM = el.currentSpanM * 1.68f;
                    recalib = true;
                }
            }
            if (el.totalLoadN * 1.65f > el.capacityN) {
                el.capacityN = el.totalLoadN * 1.68f;
                el.baseCapacityN = el.capacityN;   // (the as-built capacity: the damage refresh must not fall back to the uncalibrated one)
                recalib = true;
            }
        }
    }
    if (recalib) solveLoads(*bs);
    return bs;
}

// -------------------------------------------------- top-down load solver --

void StructuralManager::solveLoads(BuildingStructure& bs) const {
    const int n = (int)bs.elements.size();
    if (n == 0) return;
    const bool designPass = !bs.designEccSet;   // the first solve fixes the as-built margins (shear, joints)

    // 1. Connectivity to grounded elements (BFS from grounded intact elements)
    std::vector<uint8_t> vis(n, 0);
    std::queue<int> q;
    for (int i = 0; i < n; ++i) {
        bs.elements[i].hasGroundPath = false;
        if (bs.elements[i].state != ElemState::Failed && bs.elements[i].grounded) {
            vis[i] = 1;
            bs.elements[i].hasGroundPath = true;
            q.push(i);
        }
    }
    // Build reverse adjacency for upward traversal from grounded elements
    std::vector<std::vector<int>> revAdj(n);
    for (int i = 0; i < n; ++i) {
        if (bs.elements[i].state == ElemState::Failed) continue;
        for (const StructEdge& e : bs.elements[i].edges) {
            if (bs.elements[e.to].state == ElemState::Failed || e.broken) continue;
            revAdj[e.to].push_back(i);
        }
    }
    while (!q.empty()) {
        int u = q.front(); q.pop();
        for (int v : revAdj[u]) {
            if (!vis[v]) {
                vis[v] = 1;
                bs.elements[v].hasGroundPath = true;
                q.push(v);
            }
        }
    }

    // 2. Sort active elements top-down (highest maxV[1] first)
    std::vector<int> order;
    order.reserve(n);
    for (int i = 0; i < n; ++i)
        if (bs.elements[i].state != ElemState::Failed) order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        if (bs.elements[a].maxV[1] != bs.elements[b].maxV[1])
            return bs.elements[a].maxV[1] > bs.elements[b].maxV[1];
        return bs.elements[a].centerW.y > bs.elements[b].centerW.y;
    });

    // 3. Top-down load propagation with 3 relaxation iterations. A load goes down through every support that still has a ground
    //    path and a joint that holds, shared by contact area and by stiffness (a damaged member is softer: it attracts less and sheds
    //    its share to the intact ones). The load each joint passes on is kept: the ties are checked against it below.
    std::vector<float> extraLoad(n, 0.0f);
    auto stiffW = [&](const StructElement& nb) { return std::max(0.15f, 1.0f - 0.7f * nb.damage); };
    for (int iter = 0; iter < 3; ++iter) {
        std::fill(extraLoad.begin(), extraLoad.end(), 0.0f);
        for (StructElement& e0 : bs.elements) for (StructEdge& e : e0.edges) e.loadN = 0.0f;
        for (int u : order) {
            StructElement& el = bs.elements[u];
            float myLoad = el.deadLoadN + el.liveLoadN + extraLoad[u];
            if (el.grounded) continue;
            float downAreaSum = 0.0f;
            float latAreaSum = 0.0f;
            for (const StructEdge& e : el.edges) {
                const StructElement& nb = bs.elements[e.to];
                if (nb.state == ElemState::Failed || !nb.hasGroundPath || e.broken) continue;
                if (e.downward) downAreaSum += e.contactAreaM2 * stiffW(nb);
                else latAreaSum += e.contactAreaM2;
            }
            if (downAreaSum > 1e-5f) {
                for (StructEdge& e : el.edges) {
                    const StructElement& nb = bs.elements[e.to];
                    if (nb.state == ElemState::Failed || !nb.hasGroundPath || !e.downward || e.broken) continue;
                    float share = myLoad * (e.contactAreaM2 * stiffW(nb) / downAreaSum);
                    extraLoad[e.to] += share;
                    e.loadN = share;
                }
            } else if (latAreaSum > 1e-5f) {
                // Transfer sideways to adjacent beam/slab/wall (cantilever/span tie)
                for (StructEdge& e : el.edges) {
                    const StructElement& nb = bs.elements[e.to];
                    if (nb.state == ElemState::Failed || !nb.hasGroundPath || e.downward || e.broken) continue;
                    float share = myLoad * (e.contactAreaM2 / latAreaSum) * 0.85f;
                    extraLoad[e.to] += share;
                    e.loadN = share;
                }
            }
        }
    }

    // 3b. Overturning moment of each storey (rigid-diaphragm eccentric loading). The floors above a
    //     storey are a stiff block resting on its columns and walls, which share the storey load as axial
    //     springs: N_i = A_i (W / A + M . d_i / I), with M = W e the moment of the load about the support
    //     centroid. The intact building's own eccentricity was designed for (its members are sized for
    //     it), so only the change since then moves load: supports lost on one side, or a heavy mass
    //     resting off-centre, load the supports on the far side, which overload first, and the building
    //     leans towards the damage until its centre of mass leaves the footprint and it tips.
    {
        struct Band { int floorIdx, bandY0; float yTop; std::vector<int> ids; };
        std::vector<Band> bandsV;
        for (int i = 0; i < n; ++i) {
            const StructElement& el = bs.elements[i];
            if ((el.kind != ElemKind::Column && el.kind != ElemKind::Wall) || el.state == ElemState::Failed || !el.hasGroundPath) continue;
            Band* bd = nullptr;
            for (Band& b : bandsV)
                if (b.floorIdx == el.floorIdx && b.bandY0 == el.bandY0) { bd = &b; break; }
            if (!bd) { bandsV.push_back({el.floorIdx, el.bandY0, -1e9f, {}}); bd = &bandsV.back(); }
            bd->ids.push_back(i);
            bd->yTop = std::max(bd->yTop, el.maxV[1] * VS);
        }
        const bool firstSolve = !bs.designEccSet;
        bs.maxExcessEccM = 0.0f;
        bs.overturnRatio = 0.0f;
        for (Band& bd : bandsV) {
            if (bd.ids.size() < 2) continue;
            // the support centroid and the second moments of the supports' areas about it
            double A = 0, cx = 0, cz = 0, W = 0;
            float sMinX = 1e9f, sMaxX = -1e9f, sMinZ = 1e9f, sMaxZ = -1e9f;
            for (int i : bd.ids) {
                const StructElement& el = bs.elements[i];
                double a = std::max(1e-3f, el.crossAreaM2);
                A += a; cx += a * el.centerW.x; cz += a * el.centerW.z;
                W += el.deadLoadN + el.liveLoadN + extraLoad[i];
                sMinX = std::min(sMinX, el.minV[0] * VS); sMaxX = std::max(sMaxX, el.maxV[0] * VS);
                sMinZ = std::min(sMinZ, el.minV[2] * VS); sMaxZ = std::max(sMaxZ, el.maxV[2] * VS);
            }
            cx /= A; cz /= A;
            // what the load paths deliver to the storey (W, moment about the support centroid) ...
            double mtx = 0, mtz = 0, own = 0, ownX = 0, ownZ = 0;
            for (int i : bd.ids) {
                const StructElement& el = bs.elements[i];
                double ni = el.deadLoadN + el.liveLoadN + extraLoad[i];
                mtx += ni * (el.centerW.x - cx); mtz += ni * (el.centerW.z - cz);
                double oi = el.deadLoadN + el.liveLoadN;
                own += oi; ownX += oi * (el.centerW.x - cx); ownZ += oi * (el.centerW.z - cz);
            }
            // ... against what it really carries: everything intact above its top, wherever it sits
            double mSum = 0, px = 0, pz = 0;
            for (int j = 0; j < n; ++j) {
                const StructElement& el = bs.elements[j];
                if (el.state == ElemState::Failed || el.centerW.y < bd.yTop - 0.05f) continue;
                double w = el.deadLoadN + el.liveLoadN;
                mSum += w; px += w * (el.centerW.x - cx); pz += w * (el.centerW.z - cz);
            }
            if (mSum <= 1.0 || W <= 1.0) continue;
            const double Wtrue = mSum + own;
            // residual force and moment the load paths miss (as an eccentricity of the true load)
            const float dw = (float)((Wtrue - W) / Wtrue);
            Vec3 ecc((float)((px + ownX - mtx) / Wtrue), 0.0f, (float)((pz + ownZ - mtz) / Wtrue));
            Vec3 ecc0 = ecc;
            float dw0 = dw;
            bool known = false;
            for (const BuildingStructure::BandRef& r : bs.designEcc)
                if (r.floorIdx == bd.floorIdx && r.bandY0 == bd.bandY0) { ecc0 = r.ecc; dw0 = r.dw; known = true; break; }
            if (!known) bs.designEcc.push_back({bd.floorIdx, bd.bandY0, ecc, dw});
            if (firstSolve) continue;
            Vec3 de = ecc - ecc0;
            float del = length(de);
            const double dW = Wtrue * (double)(dw - dw0);
            bs.maxExcessEccM = std::max(bs.maxExcessEccM, del);
            // how far the load sits towards the edge of the supports (1 = at the edge: it tips)
            {
                float hx = std::max(0.25f, 0.5f * (sMaxX - sMinX)), hz = std::max(0.25f, 0.5f * (sMaxZ - sMinZ));
                float bx = 0.5f * (sMinX + sMaxX), bz = 0.5f * (sMinZ + sMaxZ);
                float r = std::max(std::fabs((float)(cx + (px + ownX) / Wtrue) - bx) / hx, std::fabs((float)(cz + (pz + ownZ) / Wtrue) - bz) / hz);
                if (del > 0.05f) bs.overturnRatio = std::max(bs.overturnRatio, r);
            }
            if (std::fabs(dW) > 1.0)
                for (int i : bd.ids) {   // load the paths lost (or double counted) shared by area
                    const StructElement& el = bs.elements[i];
                    extraLoad[i] += (float)(dW * std::max(1e-3f, el.crossAreaM2) / A);
                }
            if (del < 0.05f) continue;
            double Ixx = 0, Izz = 0, Ixz = 0;
            for (int i : bd.ids) {
                const StructElement& el = bs.elements[i];
                double a = std::max(1e-3f, el.crossAreaM2), dx = el.centerW.x - cx, dz = el.centerW.z - cz;
                Ixx += a * dx * dx; Izz += a * dz * dz; Ixz += a * dx * dz;
            }
            // supports nearly in one line resist little about the other axis: keep the inverse bounded
            double reg = 0.02 * A;
            Ixx += reg; Izz += reg;
            double det = Ixx * Izz - Ixz * Ixz;
            if (det <= 1e-9) continue;
            double i00 = Izz / det, i01 = -Ixz / det, i11 = Ixx / det;
            double gx = i00 * de.x + i01 * de.z, gz = i01 * de.x + i11 * de.z;
            for (int i : bd.ids) {
                const StructElement& el = bs.elements[i];
                double a = std::max(1e-3f, el.crossAreaM2), dx = el.centerW.x - cx, dz = el.centerW.z - cz;
                double dN = a * Wtrue * (dx * gx + dz * gz);
                // a support cannot pull: lifted off, it simply carries nothing
                float selfN = el.deadLoadN + el.liveLoadN;
                extraLoad[i] = (float)std::max((double)extraLoad[i] + dN, (double)-selfN);
            }
        }
        if (firstSolve) bs.designEccSet = true;
    }

    // 4. Evaluate utilization, safety factor, and unsupported slab span
    bs.minSafetyFactor = 99.0f;
    bs.intactCount = 0;
    bs.preFailingCount = 0;
    bs.failedCount = 0;

    for (int i = 0; i < n; ++i) {
        StructElement& el = bs.elements[i];
        if (el.state == ElemState::Failed) {
            el.utilization = 2.0f;
            el.safetyFactor = 0.0f;
            bs.failedCount++;
            continue;
        }
        el.totalLoadN = el.deadLoadN + el.liveLoadN + extraLoad[i];
        if (!el.hasGroundPath) {
            el.utilization = 2.0f;
            el.safetyFactor = 0.0f;
        } else {
            const float capEff = el.capacityN * (1.0f - std::min(0.97f, el.damage));
            el.utilization = el.totalLoadN / std::max(1.0f, capEff);
            el.safetyFactor = capEff / std::max(1.0f, el.totalLoadN);
            // shear at the supports of a slab / beam: half the load goes into each end. As built, the members are sized with a margin on the
            // load they carry (the first solve fixes it); a load beyond what the material's shear strength and that margin allow punches / shears it off.
            if ((el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam)) {
                const float V = 0.5f * el.totalLoadN;
                if (designPass) el.shearCapN = std::max(el.shearCapN, 2.0f * V);
                el.shearSF = el.shearCapN * (1.0f - std::min(0.97f, el.damage)) / std::max(1.0f, V);
                el.safetyFactor = std::min(el.safetyFactor, el.shearSF);
                el.utilization = std::max(el.utilization, 1.0f / std::max(0.05f, el.safetyFactor));
            }
            // ties to neighbours (the edges that do not simply bear downward): a joint that has to pass on more than it was built for lets go
            float jsf = 99.0f;
            for (StructEdge& e : el.edges) {
                if (e.downward || e.broken || e.loadN <= 1.0f) continue;
                if (designPass) e.capN = std::max(e.capN, 2.2f * e.loadN);
                const float cap = e.capN * (1.0f - 0.6f * std::max(el.damage, bs.elements[e.to].damage));
                jsf = std::min(jsf, cap / e.loadN);
                if (e.loadN > cap) e.broken = true;
            }
            el.jointSF = jsf;
            el.residual = std::clamp((el.baseCapacityN > 1.0f ? el.capacityN / el.baseCapacityN : 1.0f) * (1.0f - el.damage), 0.0f, 1.0f);
        }

        // Slab/Roof/Beam unsupported span & cantilever check
        if ((el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam) && !el.grounded) {
            int downSupports = 0;
            float nearestSupportDist = 1e9f;
            for (const StructEdge& e : el.edges) {
                const StructElement& nb = bs.elements[e.to];
                if (nb.state == ElemState::Failed || !nb.hasGroundPath) continue;
                if (e.downward) {
                    ++downSupports;
                    float dx = el.centerW.x - nb.centerW.x;
                    float dz = el.centerW.z - nb.centerW.z;
                    nearestSupportDist = std::min(nearestSupportDist, std::hypot(dx, dz));
                }
            }
            if (downSupports == 0) {
                // Only laterally tied (cantilever / unsupported bay): measure distance to nearest laterally supported neighbor
                float latDist = 1e9f;
                for (const StructEdge& e : el.edges) {
                    const StructElement& nb = bs.elements[e.to];
                    if (nb.state == ElemState::Failed || !nb.hasGroundPath) continue;
                    float dx = el.centerW.x - nb.centerW.x;
                    float dz = el.centerW.z - nb.centerW.z;
                    latDist = std::min(latDist, std::hypot(dx, dz));
                }
                float elemExtent = std::max((el.maxV[0] - el.minV[0]) * VS, (el.maxV[2] - el.minV[2]) * VS);
                el.currentSpanM = (latDist < 1e8f) ? (latDist + elemExtent * 0.5f) : elemExtent * 2.0f;
                if (el.isCantilever && el.currentSpanM > el.maxSpanM) {
                    el.safetyFactor = std::min(el.safetyFactor, el.maxSpanM / std::max(0.1f, el.currentSpanM));
                    el.utilization = std::max(el.utilization, 1.0f / std::max(0.05f, el.safetyFactor));
                } else if (!el.isCantilever && el.currentSpanM > el.maxSpanM * 1.15f) {
                    el.safetyFactor = std::min(el.safetyFactor, (el.maxSpanM * 1.15f) / std::max(0.1f, el.currentSpanM));
                    el.utilization = std::max(el.utilization, 1.0f / std::max(0.05f, el.safetyFactor));
                }
            } else {
                el.currentSpanM = (nearestSupportDist < 1e8f) ? nearestSupportDist : 0.0f;
            }
        }

        if (el.state == ElemState::PreFailing) bs.preFailingCount++;
        else bs.intactCount++;
        if (el.safetyFactor < bs.minSafetyFactor) bs.minSafetyFactor = el.safetyFactor;
    }

    // 5. Thin-base / under-supported footprint collapse check:
    //    If a damaged building's remaining ground support drops below 22% of its original base capacity
    //    (or only 1 stub out of >=4 base supports remains under upper floors), snap the remaining thin base
    //    so buildings never stand impossibly on a tiny sliver of voxels.
    int totalGrounded = 0, aliveGrounded = 0, aliveUpper = 0;
    float initGroundCap = 0.0f, aliveGroundCap = 0.0f;
    for (int i = 0; i < n; ++i) {
        const StructElement& el = bs.elements[i];
        if (el.grounded) {
            ++totalGrounded;
            initGroundCap += el.baseCapacityN;
            if (el.state != ElemState::Failed) {
                ++aliveGrounded;
                aliveGroundCap += el.capacityN;
            }
        } else if (el.state != ElemState::Failed) {
            ++aliveUpper;
        }
    }
    bool damaged = (bs.failedCount > 0) || (initGroundCap > 1.0f && aliveGroundCap < initGroundCap * 0.92f);
    if (damaged && totalGrounded >= 3 && aliveUpper >= 3 && aliveGrounded > 0) {
        bool tooThin = (initGroundCap > 1.0f && aliveGroundCap < initGroundCap * 0.22f) ||
                       (totalGrounded >= 4 && aliveGrounded <= 1);
        if (tooThin) {
            for (int i = 0; i < n; ++i) {
                StructElement& el = bs.elements[i];
                if (el.grounded && el.state != ElemState::Failed) {
                    el.utilization = 3.0f;
                    el.safetyFactor = 0.0f;
                }
            }
            bs.minSafetyFactor = 0.0f;
        }
    }
}

// ------------------------------------------- damage refresh & toppling --

void StructuralManager::refreshDamageAndSolve(BuildingStructure& bs, bool silent, std::vector<StructuralFailRequest>& outFails) {
    // Re-check intact voxel count inside each active element only when voxels were damaged
    if (bs.voxelsDamaged) {
        bs.voxelsDamaged = false;
        for (StructElement& el : bs.elements) {
        if (el.state == ElemState::Failed) continue;
        int dx = std::max(1, el.maxV[0] - el.minV[0]);
        int dy = std::max(1, el.maxV[1] - el.minV[1]);
        int dz = std::max(1, el.maxV[2] - el.minV[2]);
        int sx = std::max(1, dx / 8), sy = std::max(1, dy / 8), sz = std::max(1, dz / 8);
        int samples = 0, alive = 0, minSlice = INT32_MAX;
        int row = 0;
        for (int y = el.minV[1]; y < el.maxV[1]; y += sy, ++row) {
            int rowA = 0;
            for (int z = el.minV[2]; z < el.maxV[2]; z += sz)
                for (int x = el.minV[0]; x < el.maxV[0]; x += sx) {
                    ++samples;
                    uint8_t pal = world_.get(x, y, z);
                    if (pal && structuralMaterialSpec(mt_.material[pal]).loadBearing) { ++alive; ++rowA; }
                }
            // only the rows that held structure as built count: a window band across a wall was empty from the start (counting it
            // made every curtain-wall element "cut through" on the first re-solve of any damaged building)
            const bool builtRow = row >= 32 || el.liveRowMask == 0 || (el.liveRowMask >> row) & 1u;
            if (builtRow && rowA < minSlice) minSlice = rowA;
        }
        float volFrac = (el.initialAliveSamples > 0)
            ? std::clamp((float)alive / (float)el.initialAliveSamples, 0.0f, 1.0f)
            : ((samples > 0) ? ((float)alive / (float)samples) : 0.0f);
        float sliceFrac = (el.kind == ElemKind::Column || el.kind == ElemKind::Wall) && el.initialMinSlice > 0 && minSlice < INT32_MAX
            ? std::clamp((float)minSlice / (float)el.initialMinSlice, 0.0f, 1.0f)
            : 1.0f;
        float frac = std::min(volFrac, sliceFrac);
        float failTh = (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof) ? 0.80f : 0.62f;
        if (frac < failTh) {
            // Major structural breach (e.g. >20% floor slab or >38% column/wall section destroyed)
            el.state = ElemState::Failed;
            el.capacityN = 0.0f;
        } else if (frac < 0.90f) {
            // Non-compounding nonlinear capacity loss (Euler buckling I ~ t^3) from baseCapacityN
            float t = (frac - failTh) / std::max(0.08f, 0.90f - failTh);
            el.capacityN = el.baseCapacityN * std::max(0.08f, t * t);
        } else {
            // Minor surface chips (<12% loss, e.g. bullets/light taps) never weaken or collapse the structure
            el.capacityN = el.baseCapacityN;
        }
    }
    }

    // a joint that lets go cuts a load path: the loads are redistributed and checked again (a chain of joints can go one after the other)
    auto brokenJoints = [&]() { int c = 0; for (const StructElement& el : bs.elements) for (const StructEdge& e : el.edges) c += e.broken ? 1 : 0; return c; };
    const int brokenBefore = brokenJoints();
    int brokenNow = brokenBefore;
    for (int pass = 0; pass < 6; ++pass) {
        solveLoads(bs);
        int b = brokenJoints();
        if (b == brokenNow) break;
        brokenNow = b;
    }
    stats_.jointsBroken += brokenNow - brokenBefore;
    checkToppling(bs, outFails);

    // Transition newly overloaded/disconnected elements into PreFailing (or instant silent fail on reload)
    for (StructElement& el : bs.elements) {
        if (el.state != ElemState::Intact) continue;
        bool overloaded = (el.safetyFactor < 1.0f) || !el.hasGroundPath;
        if (!overloaded) continue;
        if (silent || bs.silentMode) {
            el.state = ElemState::Failed;
            StructuralFailRequest req;
            req.buildingId = bs.buildingId;
            req.elemId = el.id;
            for (int k = 0; k < 3; ++k) { req.minV[k] = el.minV[k]; req.maxV[k] = el.maxV[k]; }
            req.centerW = el.centerW;
            req.silent = true;
            outFails.push_back(req);
        } else {
            el.state = ElemState::PreFailing;
            // Pre-failure buildup 0.30..1.85 s (more severe overload -> faster failure)
            el.preFailTimer = std::clamp(0.32f + 1.45f * std::max(0.0f, el.safetyFactor), 0.30f, 1.85f);
            el.creakAccum = 0.0f;
        }
    }
    bs.dirty = false;
    bs.silentMode = false;
}

static float cross2D(const Vec2& o, const Vec2& a, const Vec2& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

static std::vector<Vec2> convexHull2D(std::vector<Vec2> pts) {
    if (pts.size() <= 2) return pts;
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    std::vector<Vec2> h;
    h.reserve(pts.size() * 2);
    for (const Vec2& p : pts) {
        while (h.size() >= 2 && cross2D(h[h.size() - 2], h[h.size() - 1], p) <= 0.0f) h.pop_back();
        h.push_back(p);
    }
    size_t lower = h.size() + 1;
    for (int i = (int)pts.size() - 2; i >= 0; --i) {
        while (h.size() >= lower && cross2D(h[h.size() - 2], h[h.size() - 1], pts[i]) <= 0.0f) h.pop_back();
        h.push_back(pts[i]);
    }
    if (!h.empty()) h.pop_back();
    return h;
}

void StructuralManager::checkToppling(BuildingStructure& bs, std::vector<StructuralFailRequest>& outFails) {
    if (bs.toppleTriggered || bs.collapseArmed || bs.floorCount < 2) return;
    float heightM = (bs.aabbMax[1] - bs.aabbMin[1]) * VS;
    if (heightM < 5.0f) return;

    // Global stability of every storey but the top ones: the block above a storey either stands on
    // what is left of the storey's supports, tips over the edge of them (its centre of mass outside
    // their footprint), or, with (nearly) all of them gone, drops onto the storey below.
    // The highest compromised storey decides: with several storeys cut (a demolition wedge), the
    // block above the top of the cut turns into the void the cut left below it.
    const int maxCheckFloor = std::max(1, bs.floorCount - 2);
    for (int f = maxCheckFloor; f >= 0; --f) {
        int totalVert = 0, failedVert = 0;
        float supMinX = 1e9f, supMaxX = -1e9f, supMinZ = 1e9f, supMaxZ = -1e9f;
        std::vector<Vec2> supPts;
        Vec3 supSum(0, 0, 0);
        float supArea = 0.0f, initArea = 0.0f;
        int cutY = bs.aabbMax[1];
        for (const StructElement& el : bs.elements) {
            if (el.floorIdx != f) continue;
            if (el.kind != ElemKind::Column && el.kind != ElemKind::Wall) continue;
            ++totalVert;
            initArea += el.crossAreaM2;
            if (el.state == ElemState::Failed) {
                ++failedVert;
                cutY = std::min(cutY, el.maxV[1]);
            } else if (el.hasGroundPath) {
                float x0 = el.minV[0] * VS, x1 = el.maxV[0] * VS;
                float z0 = el.minV[2] * VS, z1 = el.maxV[2] * VS;
                supMinX = std::min(supMinX, x0);
                supMaxX = std::max(supMaxX, x1);
                supMinZ = std::min(supMinZ, z0);
                supMaxZ = std::max(supMaxZ, z1);
                supPts.push_back(Vec2(x0, z0));
                supPts.push_back(Vec2(x1, z0));
                supPts.push_back(Vec2(x1, z1));
                supPts.push_back(Vec2(x0, z1));
                supSum = supSum + el.centerW * el.crossAreaM2;
                supArea += el.crossAreaM2;
            }
        }
        if (totalVert < 3 || failedVert == 0) continue;
        const float failedFrac = (float)failedVert / (float)totalVert;

        // the block above: everything intact over the cut
        Vec3 comSum(0, 0, 0);
        float massAbove = 0.0f;
        for (const StructElement& el : bs.elements) {
            if (el.state == ElemState::Failed || el.centerW.y < cutY * VS) continue;
            if (el.floorIdx < f) continue;
            float m = (el.deadLoadN + el.liveLoadN) / kGravity;
            comSum = comSum + el.centerW * m;
            massAbove += m;
        }
        if (massAbove < 5000.0f) continue;
        const Vec3 com = comSum / massAbove;

        bool drop = false, topple = false;
        Vec3 tdir(1, 0, 0), pivot = com;
        if (supArea < std::max(0.05f, 0.03f * initArea)) {
            // the storey is cut through: the block drops onto the one below and pancakes
            drop = failedFrac >= 0.5f;
        } else {
            if (failedFrac < 0.15f) continue;
            const Vec3 supCtr = supSum / supArea;
            // 2D Convex Hull of remaining supports: catches corner/diagonal column cuts accurately
            std::vector<Vec2> hull = convexHull2D(std::move(supPts));
            const float margin = 0.6f;
            float maxSigned = -1e9f;
            Vec2 bestN(0.0f, 0.0f);
            Vec2 bestEdgePt(com.x, com.z);
            if (hull.size() >= 3) {
                Vec2 c2(com.x, com.z);
                for (size_t i = 0; i < hull.size(); ++i) {
                    Vec2 a = hull[i], b = hull[(i + 1) % hull.size()];
                    Vec2 e = Vec2(b.x - a.x, b.y - a.y);
                    float elen = std::sqrt(e.x * e.x + e.y * e.y);
                    if (elen < 1e-4f) continue;
                    // Outward normal for CCW hull in (x, z)
                    Vec2 n(e.y / elen, -e.x / elen);
                    float sd = (c2.x - a.x) * n.x + (c2.y - a.y) * n.y;
                    if (sd > maxSigned) {
                        maxSigned = sd;
                        bestN = n;
                        float t = std::clamp(((c2.x - a.x) * e.x + (c2.y - a.y) * e.y) / (elen * elen), 0.0f, 1.0f);
                        bestEdgePt = Vec2(a.x + e.x * t, a.y + e.y * t);
                    }
                }
            } else {
                float exX = std::max(0.0f, com.x - (supMaxX - margin)) - std::max(0.0f, (supMinX + margin) - com.x);
                float exZ = std::max(0.0f, com.z - (supMaxZ - margin)) - std::max(0.0f, (supMinZ + margin) - com.z);
                if (exX != 0.0f || exZ != 0.0f) {
                    maxSigned = 1.0f;
                    float l = std::sqrt(exX * exX + exZ * exZ);
                    bestN = Vec2(exX / std::max(l, 1e-4f), exZ / std::max(l, 1e-4f));
                    bestEdgePt = Vec2(com.x, com.z);
                }
            }
            if (maxSigned > -margin) {
                topple = true;
                tdir = Vec3(bestN.x, 0.0f, bestN.y);
                if (length(tdir) < 1e-4f) tdir = Vec3(com.x - supCtr.x, 0.0f, com.z - supCtr.z);
                float tl = length(tdir);
                tdir = (tl > 1e-4f) ? tdir / tl : Vec3(1, 0, 0);
                // Hinge line ~1.1 m inward from the crushing hull edge, on the near side of CoM
                const float crush = 1.1f;
                float px = bestEdgePt.x - tdir.x * crush;
                float pz = bestEdgePt.y - tdir.z * crush;
                if ((com.x - px) * tdir.x + (com.z - pz) * tdir.z < 0.35f) {
                    px = com.x - tdir.x * 0.4f;
                    pz = com.z - tdir.z * 0.4f;
                }
                pivot = Vec3(px, cutY * VS, pz);
            }
        }
        if (!drop && !topple) continue;
        if (drop)
            logf("structural: building %u storey %d gives way - %d/%d supports failed, the %.0f t block above drops (cut y %.1f)",
                 bs.buildingId, f, failedVert, totalVert, massAbove / 1000.0f, cutY * VS);
        else
            logf("structural: building %u storey %d - %d/%d supports failed, the %.0f t block above topples (com %.1f %.1f, supports x %.1f..%.1f z %.1f..%.1f)",
                 bs.buildingId, f, failedVert, totalVert, massAbove / 1000.0f, com.x, com.z, supMinX, supMaxX, supMinZ, supMaxZ);

        StructuralFailRequest req;
        req.buildingId = bs.buildingId;
        req.elemId = -1;
        if (drop) {
            // nothing grounded holds the storey up any more: all of it goes with the block above, the members that still
            // stand included - left behind as static voxels they would hold the falling block up in mid-air
            for (const StructElement& el : bs.elements)
                if (el.floorIdx == f && (el.kind == ElemKind::Column || el.kind == ElemKind::Wall) && !el.hasGroundPath)
                    cutY = std::min(cutY, el.minV[1]);
        }
        req.minV[0] = bs.aabbMin[0]; req.minV[1] = cutY; req.minV[2] = bs.aabbMin[2];
        req.maxV[0] = bs.aabbMax[0]; req.maxV[1] = bs.aabbMax[1]; req.maxV[2] = bs.aabbMax[2];
        req.centerW = com;
        req.topple = topple;
        req.drop = drop;
        req.toppleDir = tdir;
        req.hasPivot = topple;
        req.pivot = pivot;
        req.massKg = massAbove;
        req.silent = bs.silentMode;
        for (const StructElement& el : bs.elements) {
            if (el.floorIdx != f || el.state == ElemState::Failed || !el.hasGroundPath) continue;
            if (el.kind != ElemKind::Column && el.kind != ElemKind::Wall) continue;
            req.supports.push_back({el.minV[0], el.minV[2], el.maxV[0], el.maxV[2]});
        }
        bs.toppleDir = tdir;
        bs.toppleCutY = cutY;
        if (topple) stats_.toppleEvents++;
        else stats_.dropEvents++;
        // the block above no longer stands on anything: its elements fail as one (no piecemeal spam)
        for (StructElement& el : bs.elements)
            if (el.state != ElemState::Failed && el.centerW.y >= cutY * VS && el.floorIdx >= f) el.state = ElemState::Failed;
        if (req.silent) {
            bs.toppleTriggered = true;
            outFails.push_back(req);
        } else {
            // a moment of groaning and cracking before it goes (a heavier block holds a little longer)
            bs.collapseArmed = true;
            bs.collapseTimer = immediateCollapse ? 0.0f : std::clamp(0.35f + 0.12f * std::log10(std::max(10.0f, massAbove / 1000.0f)), 0.4f, 0.9f);
            bs.groanAccum = 1.0f;   // groan at once
            bs.pendingCollapse = req;
        }
        return;
    }
}

// ---------------------------------------- events, live loads & pancake --

void StructuralManager::ensureBuiltBeforeDamage(int minX, int minZ, int maxX, int maxZ) {
    const int qual = settings_.gameplay.structuralRealism;
    if (qual <= 0) return;
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(minX, minZ, maxX, maxZ, ids);
    for (uint32_t id : ids) {
        if (graphs_.find(id) != graphs_.end()) continue;
        buildAndSolveSync(id);
    }
}

void StructuralManager::onWorldDamaged(int minX, int minY, int minZ, int maxX, int maxY, int maxZ, bool silent) {
    (void)minY; (void)maxY;
    const int qual = settings_.gameplay.structuralRealism;
    if (qual <= 0) return;

    std::vector<uint32_t> ids;
    gatherBuildingsInBox(minX, minZ, maxX, maxZ, ids);
    for (uint32_t id : ids) {
        auto it = graphs_.find(id);
        if (it != graphs_.end()) {
            it->second->dirty = true;
            it->second->voxelsDamaged = true;
            if (silent) it->second->silentMode = true;
            it->second->lastTouchedTime = time_;
            if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), id) == dirtyQueue_.end())
                dirtyQueue_.push_back(id);
            continue;
        }
        if (buildingInFlight_.count(id)) continue;
        const world::Building* bp = lookupBuilding(id);
        if (!bp) continue;
        const world::Building bCopy = *bp;
        buildingInFlight_.insert(id);
        inFlightCount_->fetch_add(1);
        auto alive = alive_;
        auto counter = inFlightCount_;
        jobs_.submit([this, bCopy, qual, silent, alive, counter] {
            if (*alive) {
                BuildResult r;
                r.buildingId = bCopy.id;
                r.silent = silent;
                r.graph = buildGraphForBuilding(bCopy, qual);
                if (*alive) buildDone_.push(std::move(r));
            }
            counter->fetch_sub(1);
        });
    }
}

void StructuralManager::onRegionReloadedEdited(int rx, int rz) {
    if (settings_.gameplay.structuralRealism <= 0) return;
    int minX = rx * world::kRegionChunks * CH;
    int minZ = rz * world::kRegionChunks * CH;
    int maxX = minX + world::kRegionChunks * CH - 1;
    int maxZ = minZ + world::kRegionChunks * CH - 1;
    onWorldDamaged(minX, -1000, minZ, maxX, 1000, maxZ, true /*silent*/);
}

void StructuralManager::clearLiveLoads() {
    for (auto& kv : graphs_)
        for (StructElement& el : kv.second->elements) el.liveLoadN = 0.0f;
}

void StructuralManager::addLiveLoad(const Vec3& worldPos, float radiusM, float massKg) {
    if (settings_.gameplay.structuralRealism <= 0 || massKg <= 0.0f) return;
    int vx = (int)std::floor(worldPos.x / VS);
    int vz = (int)std::floor(worldPos.z / VS);
    int rv = std::max(1, (int)std::ceil(radiusM / VS));
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(vx - rv, vz - rv, vx + rv, vz + rv, ids);
    for (uint32_t id : ids) {
        auto it = graphs_.find(id);
        if (it == graphs_.end()) continue;
        BuildingStructure& bs = *it->second;
        int bestElem = -1;
        float bestD = 1e9f;
        for (int i = 0; i < (int)bs.elements.size(); ++i) {
            const StructElement& el = bs.elements[i];
            if (el.state == ElemState::Failed) continue;
            if (el.kind != ElemKind::Slab && el.kind != ElemKind::Roof && el.kind != ElemKind::Beam) continue;
            if (worldPos.y < el.minV[1] * VS - 0.5f || worldPos.y > el.maxV[1] * VS + 3.0f) continue;
            float d = std::hypot(worldPos.x - el.centerW.x, worldPos.z - el.centerW.z);
            if (d < bestD && d <= radiusM + 6.0f) { bestD = d; bestElem = i; }
        }
        if (bestElem >= 0) {
            bs.elements[bestElem].liveLoadN += massKg * kGravity;
            bs.dirty = true;
            if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), id) == dirtyQueue_.end())
                dirtyQueue_.push_back(id);
        }
    }
}

bool StructuralManager::evaluateSlabImpact(const Vec3& worldPos, float fallingMassKg, float impactSpeedMs,
                                           int outMinV[3], int outMaxV[3], uint32_t& outBuildingId,
                                           float* outSlabMassKg, float* outAbsorbedJ) {
    if (settings_.gameplay.structuralRealism <= 0 || fallingMassKg < 1000.0f) return false;
    int vx = (int)std::floor(worldPos.x / VS);
    int vz = (int)std::floor(worldPos.z / VS);
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(vx - 2, vz - 2, vx + 2, vz + 2, ids);
    float impactEnergyJ = 0.5f * fallingMassKg * impactSpeedMs * impactSpeedMs + fallingMassKg * kGravity * 0.6f;

    for (uint32_t id : ids) {
        BuildingStructure* bs = ensureGraphSync(id);
        if (!bs) continue;
        int bestSlab = -1;
        float bestD = 1e9f;
        for (int i = 0; i < (int)bs->elements.size(); ++i) {
            const StructElement& el = bs->elements[i];
            if (el.state == ElemState::Failed) continue;
            if (el.kind != ElemKind::Slab && el.kind != ElemKind::Roof) continue;
            // the slab struck, or - struck on the columns standing on it - the slab those columns punch
            // through: anything from just above the contact to a storey below it
            float dy = worldPos.y - el.centerW.y;
            if (dy < -1.0f || dy > 4.5f) continue;
            float d = std::hypot(worldPos.x - el.centerW.x, worldPos.z - el.centerW.z);
            // only the bay struck (the slab under the contact, not one across the floor)
            float reach = 0.5f * std::max((el.maxV[0] - el.minV[0]), (el.maxV[2] - el.minV[2])) * VS + 1.5f;
            if (d > reach) continue;
            float score = d + 2.0f * std::fabs(dy - 0.5f);   // nearest, then the highest one under it
            if (score < bestD) { bestD = score; bestSlab = i; }
        }
        if (bestSlab >= 0) {
            StructElement& sl = bs->elements[bestSlab];
            stats_.slabImpactChecks++;
            if (impactEnergyJ > sl.punchingCapJ) {
                sl.state = ElemState::Failed;
                for (int k = 0; k < 3; ++k) { outMinV[k] = sl.minV[k]; outMaxV[k] = sl.maxV[k]; }
                outBuildingId = id;
                if (outSlabMassKg) *outSlabMassKg = sl.deadLoadN / kGravity;
                if (outAbsorbedJ) *outAbsorbedJ = sl.punchingCapJ;
                bs->dirty = true;
                bs->voxelsDamaged = true;
                if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), id) == dirtyQueue_.end())
                    dirtyQueue_.push_back(id);
                stats_.pancakeBreaks++;
                return true;
            }
            // a blow it survives still cracks it: repeated impacts (debris raining onto the same
            // floor) wear the slab's punching capacity down until a later one goes through
            if (impactEnergyJ > 0.25f * sl.punchingCapJ) sl.punchingCapJ = std::max(0.2f * sl.punchingCapJ, sl.punchingCapJ - 0.5f * impactEnergyJ);
        }
    }
    return false;
}

float StructuralManager::applyImpactDamage(const Vec3& worldPos, float energyJ, float radiusM) {
    if (settings_.gameplay.structuralRealism <= 0 || energyJ < 2000.0f) return 0.0f;
    const int vx = (int)std::floor(worldPos.x / VS), vz = (int)std::floor(worldPos.z / VS);
    const int rv = std::max(1, (int)std::ceil(radiusM / VS));
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(vx - rv, vz - rv, vx + rv, vz + rv, ids);
    float added = 0.0f;
    for (uint32_t id : ids) {
        auto it = graphs_.find(id);
        if (it == graphs_.end()) continue;
        BuildingStructure& bs = *it->second;
        int best = -1;
        float bestD = 1e9f;
        for (int i = 0; i < (int)bs.elements.size(); ++i) {
            const StructElement& el = bs.elements[i];
            if (el.state == ElemState::Failed) continue;
            const float m = radiusM;
            if (worldPos.x < el.minV[0] * VS - m || worldPos.x > el.maxV[0] * VS + m || worldPos.z < el.minV[2] * VS - m || worldPos.z > el.maxV[2] * VS + m ||
                worldPos.y < el.minV[1] * VS - m || worldPos.y > el.maxV[1] * VS + m) continue;
            const float d = length(worldPos - el.centerW);
            if (d < bestD) { bestD = d; best = i; }
        }
        if (best < 0) continue;
        StructElement& el = bs.elements[best];
        // what the member can absorb before it is finished: a slab its punching energy, a column / wall the crushing of a tenth of its length
        float absorbJ = (el.kind == ElemKind::Slab || el.kind == ElemKind::Roof || el.kind == ElemKind::Beam)
            ? el.punchingCapJ
            : 0.1f * el.crossAreaM2 * (el.maxV[1] - el.minV[1]) * VS * materialCrushEnergyPerM3(el.dominantMat);
        const float d = std::min(0.9f - el.damage, 0.5f * energyJ / std::max(1.0f, absorbJ));   // an impact adds up to half the member's remaining life
        if (d <= 0.0f) continue;
        el.damage += d;
        added = std::max(added, d);
        bs.dirty = true;
        if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), id) == dirtyQueue_.end()) dirtyQueue_.push_back(id);
    }
    return added;
}

void StructuralManager::integrateBuiltGraphs() {
    BuildResult r;
    int integrated = 0;
    while (integrated < 4 && buildDone_.pop(r)) {
        ++integrated;
        buildingInFlight_.erase(r.buildingId);
        if (!r.graph) continue;
        r.graph->dirty = true;
        r.graph->voxelsDamaged = true;
        r.graph->silentMode = r.silent;
        r.graph->lastTouchedTime = time_;
        uint32_t id = r.buildingId;
        graphs_[id] = std::move(r.graph);
        if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), id) == dirtyQueue_.end())
            dirtyQueue_.push_back(id);
    }
}

void StructuralManager::update(float dt, std::vector<StructuralFailRequest>& outFails, std::vector<StructuralPreFailFx>& outPreFx) {
    time_ += dt;
    outFails.clear();
    outPreFx.clear();

    const int qual = settings_.gameplay.structuralRealism;
    if (qual <= 0) {
        stats_.solveMsThisFrame = 0.0f;
        return;
    }

    creakGlobalCooldown_ -= dt;
    double t0 = nowSeconds();
    const double deadline = deterministic_ ? std::numeric_limits<double>::infinity() : t0 + structuralBudgetMs(qual) / 1000.0;

    integrateBuiltGraphs();

    // 1. Time-sliced incremental re-solve of dirty building graphs (capped per frame in realtime mode)
    int solvedThisFrame = 0;
    const int maxSolvesPerFrame = deterministic_ ? 1024 : 2;
    while (!dirtyQueue_.empty()) {
        uint32_t id = dirtyQueue_.back();
        dirtyQueue_.pop_back();
        auto it = graphs_.find(id);
        if (it != graphs_.end() && it->second->dirty) {
            refreshDamageAndSolve(*it->second, it->second->silentMode, outFails);
            ++solvedThisFrame;
        }
        if (solvedThisFrame >= maxSolvesPerFrame || nowSeconds() > deadline) break;
    }

    // 2. Step pre-failure timers (0.3..2.0 s buildup: creaks, dust trickle, light shake -> detach)
    int failCap = maxSimultaneousFails(qual);
    int emittedFails = (int)outFails.size();
    int totalElems = 0, preCount = 0, failCount = 0;

    for (auto& kv : graphs_) {
        BuildingStructure& bs = *kv.second;
        totalElems += (int)bs.elements.size();
        // Sustained overload wears a member down (creep, micro-cracking): above 85 % utilisation its capacity falls by up to 3 % a second.
        // As it weakens, its neighbours take more, and a structure that lost a support fails in sequence over seconds, not in one step.
        {
            bool wore = false;
            for (StructElement& el : bs.elements) {
                if (el.state != ElemState::Intact || !el.hasGroundPath || el.utilization <= 0.85f) continue;
                el.damage = std::min(0.97f, el.damage + 0.03f * std::min(1.0f, (el.utilization - 0.85f) / 0.15f) * dt);
                wore = true;
            }
            bs.creepTimer += dt;
            if (wore && bs.creepTimer >= 0.5f) {
                bs.creepTimer = 0.0f;
                bs.dirty = true;
                if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), kv.first) == dirtyQueue_.end()) dirtyQueue_.push_back(kv.first);
            }
        }
        // a whole block about to topple / drop: deep groans, then it lets go
        if (bs.collapseArmed) {
            bs.collapseTimer -= dt;
            bs.groanAccum += dt;
            const StructuralFailRequest& pc = bs.pendingCollapse;
            if (bs.groanAccum >= 0.45f) {
                bs.groanAccum = 0.0f;
                StructuralPreFailFx fx;
                fx.pos = pc.hasPivot ? Vec3(pc.pivot.x, pc.minV[1] * VS + 1.5f, pc.pivot.z) : Vec3(pc.centerW.x, pc.minV[1] * VS + 1.5f, pc.centerW.z);
                fx.halfExt = Vec3((pc.maxV[0] - pc.minV[0]) * VS * 0.5f, 1.5f, (pc.maxV[2] - pc.minV[2]) * VS * 0.5f);
                fx.urgency = 1.0f;
                fx.creakSound = true;
                fx.groan = true;
                fx.massKg = pc.massKg;
                outPreFx.push_back(fx);
                stats_.groanEvents++;
            }
            if (bs.collapseTimer <= 0.0f) {
                bs.collapseArmed = false;
                bs.toppleTriggered = true;
                outFails.push_back(pc);
                ++emittedFails;
            }
        }
        bool anyNewlyFailed = false;
        bs.creakCooldown -= dt;
        int dustFx = 0;
        StructElement* loudest = nullptr;
        for (StructElement& el : bs.elements) {
            if (el.state == ElemState::Failed) { ++failCount; continue; }
            if (el.state != ElemState::PreFailing) continue;
            ++preCount;
            el.preFailTimer -= dt;
            el.creakAccum += dt;
            if (!loudest || el.totalLoadN * (2.0f - std::min(1.5f, el.preFailTimer)) >
                                loudest->totalLoadN * (2.0f - std::min(1.5f, loudest->preFailTimer)))
                loudest = &el;
            if (el.creakAccum >= 0.25f) {
                el.creakAccum = 0.0f;
                if (dustFx < 4) {   // a trickle of dust and grit from the cracking members
                    ++dustFx;
                    StructuralPreFailFx fx;
                    fx.pos = el.centerW;
                    fx.halfExt = Vec3((el.maxV[0] - el.minV[0]) * VS * 0.5f,
                                      (el.maxV[1] - el.minV[1]) * VS * 0.5f,
                                      (el.maxV[2] - el.minV[2]) * VS * 0.5f);
                    fx.urgency = std::clamp(1.0f - el.preFailTimer / 1.5f, 0.1f, 1.0f);
                    fx.massKg = el.totalLoadN / kGravity;
                    outPreFx.push_back(fx);
                }
            }
            if (el.preFailTimer <= 0.0f && emittedFails < failCap) {
                if (el.damage > 0.2f) stats_.creepFailures++;
                el.state = ElemState::Failed;
                StructuralFailRequest req;
                req.buildingId = bs.buildingId;
                req.elemId = el.id;
                for (int k = 0; k < 3; ++k) { req.minV[k] = el.minV[k]; req.maxV[k] = el.maxV[k]; }
                req.centerW = el.centerW;
                req.silent = false;
                outFails.push_back(req);
                ++emittedFails;
                anyNewlyFailed = true;
            }
        }
        // one creak per building at a time (the most stressed member), a groan when it carries a storey -
        // and a few a second across the whole city, however many buildings are straining at once
        if (loudest && bs.creakCooldown <= 0.0f && creakGlobalCooldown_ <= 0.0f) {
            const StructElement& el = *loudest;
            StructuralPreFailFx fx;
            fx.pos = el.centerW;
            fx.halfExt = Vec3((el.maxV[0] - el.minV[0]) * VS * 0.5f, (el.maxV[1] - el.minV[1]) * VS * 0.5f, (el.maxV[2] - el.minV[2]) * VS * 0.5f);
            fx.urgency = std::clamp(1.0f - el.preFailTimer / 1.5f, 0.1f, 1.0f);
            fx.creakSound = true;
            fx.massKg = el.totalLoadN / kGravity;
            fx.groan = (el.kind == ElemKind::Column || el.kind == ElemKind::Wall) && el.totalLoadN > 8.0e6f;
            outPreFx.push_back(fx);
            if (fx.groan) stats_.groanEvents++;
            else stats_.creakEvents++;
            bs.creakCooldown = (fx.groan ? 0.9f : 0.32f) + 0.18f * hash01(bs.buildingId, (uint32_t)(time_ * 7.0f));
            creakGlobalCooldown_ = 0.16f;
        }
        if (anyNewlyFailed) {
            bs.dirty = true;
            bs.voxelsDamaged = true;
            if (std::find(dirtyQueue_.begin(), dirtyQueue_.end(), bs.buildingId) == dirtyQueue_.end())
                dirtyQueue_.push_back(bs.buildingId);
        }
    }

    // 3. Evict old idle graphs if > 32 active to keep memory tight
    if (graphs_.size() > 32) {
        uint32_t oldestId = 0;
        float oldestT = 1e30f;
        for (const auto& kv : graphs_) {
            if (kv.second->preFailingCount == 0 && !kv.second->collapseArmed && kv.second->lastTouchedTime < oldestT) {
                oldestT = kv.second->lastTouchedTime;
                oldestId = kv.first;
            }
        }
        if (oldestId) graphs_.erase(oldestId);
    }

    float ms = (float)((nowSeconds() - t0) * 1000.0);
    stats_.solveMsThisFrame = ms;
    stats_.maxSolveMs = std::max(stats_.maxSolveMs, ms);
    stats_.activeGraphs = (int)graphs_.size();
    stats_.totalElements = totalElems;
    stats_.preFailingElements = preCount;
    stats_.failedElements = failCount;
    stats_.pendingBuilds = inFlightCount_->load() + (int)buildDone_.size();
    for (const auto& kv : graphs_) stats_.maxExcessEccM = std::max(stats_.maxExcessEccM, kv.second->maxExcessEccM);
}

// -------------------------------------------------- sync helpers & debug --

BuildingStructure* StructuralManager::buildAndSolveSync(uint32_t buildingId, int qualityOverride) {
    const world::Building* bp = lookupBuilding(buildingId);
    if (!bp) return nullptr;
    int qual = (qualityOverride >= 1) ? qualityOverride : std::max(1, settings_.gameplay.structuralRealism);
    auto g = buildGraphForBuilding(*bp, qual);
    g->lastTouchedTime = time_;
    BuildingStructure* ptr = g.get();
    graphs_[buildingId] = std::move(g);
    return ptr;
}

void StructuralManager::resolveDirtySync(uint32_t buildingId) {
    auto it = graphs_.find(buildingId);
    if (it == graphs_.end()) return;
    std::vector<StructuralFailRequest> dummy;
    refreshDamageAndSolve(*it->second, true, dummy);
}

BuildingStructure* StructuralManager::ensureGraphSync(uint32_t buildingId) {
    auto it = graphs_.find(buildingId);
    if (it != graphs_.end()) return it->second.get();
    return buildAndSolveSync(buildingId);
}

const BuildingStructure* StructuralManager::getGraph(uint32_t buildingId) const {
    auto it = graphs_.find(buildingId);
    return it == graphs_.end() ? nullptr : it->second.get();
}

int StructuralManager::findBuildingAt(const Vec3& worldPos, float searchRadiusM) const {
    int vx = (int)std::floor(worldPos.x / VS), vz = (int)std::floor(worldPos.z / VS);
    int rv = std::max(1, (int)std::ceil(searchRadiusM / VS));
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(vx - rv, vz - rv, vx + rv, vz + rv, ids);
    int best = -1;
    float bestD = 1e9f;
    for (uint32_t id : ids) {
        const world::Building* bp = lookupBuilding(id);
        if (!bp) continue;
        const world::Building& b = *bp;
        float cx = 0.5f * (b.x0 + b.x1), cz = 0.5f * (b.z0 + b.z1);
        float d = std::hypot(worldPos.x - cx, worldPos.z - cz);
        if (d < bestD) { bestD = d; best = (int)id; }
    }
    return best;
}

DebugStructureInfo StructuralManager::inspectBuilding(const Vec3& camPos, const Vec3& camDir, float maxDistM) {
    DebugStructureInfo info;
    // Raymarch along view direction to find the nearest building the player is looking at
    int foundId = -1;
    for (float t = 4.0f; t <= maxDistM; t += 4.0f) {
        Vec3 p = camPos + camDir * t;
        int bid = findBuildingAt(p, 2.0f);
        if (bid >= 0) { foundId = bid; break; }
    }
    if (foundId < 0) foundId = findBuildingAt(camPos, 24.0f);
    if (foundId < 0) return info;

    BuildingStructure* bs = ensureGraphSync((uint32_t)foundId);
    if (!bs) return info;
    bs->lastTouchedTime = time_;
    info.valid = true;
    info.buildingId = bs->buildingId;
    info.kind = bs->kind;
    info.massTonnes = bs->totalMassKg / 1000.0f;
    info.elemCount = (int)bs->elements.size();
    info.failingCount = bs->preFailingCount + bs->failedCount;
    info.minSafetyFactor = bs->minSafetyFactor;
    info.collapseArmed = bs->collapseArmed;
    info.toppleTriggered = bs->toppleTriggered;
    info.collapseTimer = bs->collapseTimer;
    for (const StructElement& el : bs->elements) {
        if (el.state == ElemState::Failed) continue;
        if (el.grounded) info.groundedCount++;
        if (!el.hasGroundPath) info.unsupportedCount++;
        info.maxUtilization = std::max(info.maxUtilization, el.utilization);
    }
    return info;
}

// ---------------------------------------------- large-piece fracture graph --

BodyFractureGraph StructuralManager::buildBodyFractureGraph(const VoxelGrid& grid, const MaterialTables& mt,
                                                            const MassInfo& mass, bool isToppling, const Vec3& toppleDir) {
    BodyFractureGraph fg;
    fg.isToppling = isToppling;
    fg.toppleAxis = normalize(cross(Vec3(0, 1, 0), toppleDir));
    if (length(fg.toppleAxis) < 0.1f) fg.toppleAxis = Vec3(1, 0, 0);
    fg.initialMassKg = mass.mass;
    fg.heightM = grid.sy * grid.vs;
    if (mass.voxels < 256) return fg;

    // Detect weak horizontal floor joints (local minima of load-bearing density or material transitions every ~10-16 voxels)
    std::vector<int> yLoad(grid.sy, 0);
    std::vector<int> yWeak(grid.sy, 0);
    for (int y = 0; y < grid.sy; ++y) {
        for (int z = 0; z < grid.sz; ++z) {
            for (int x = 0; x < grid.sx; ++x) {
                uint8_t pal = grid.at(x, y, z);
                if (!pal) continue;
                uint8_t mid = mt.material[pal];
                if (structuralMaterialSpec(mid).loadBearing) yLoad[y]++;
                else yWeak[y]++;
            }
        }
    }

    int lastJointY = -8;
    for (int y = 4; y < grid.sy - 4; ++y) {
        bool localMin = (yLoad[y] > 0) && (yLoad[y] <= yLoad[y - 1] && yLoad[y] <= yLoad[y + 1]) &&
                        (yLoad[y] < (int)(std::max(yLoad[y - 2], yLoad[y + 2]) * 0.80f) + 2);
        bool floorCadence = (y - lastJointY >= 14) && (yLoad[y] > 0);
        if ((localMin || floorCadence) && (y - lastJointY >= 8)) {
            FractureJoint j;
            j.axis = 1;
            j.sliceCoord = y;
            float areaM2 = std::max(0.25f, (float)yLoad[y] * grid.vs * grid.vs);
            // Bending moment capacity at this floor joint (tension/shear failure at windowed floors)
            j.strengthNm = areaM2 * 0.16e6f;
            j.impulseCapNs = areaM2 * 1.2e4f;
            fg.joints.push_back(j);
            lastJointY = y;
            if (fg.joints.size() >= 12) break;
        }
    }
    return fg;
}

void StructuralManager::forgetArea(int minX, int minZ, int maxX, int maxZ) {
    std::vector<uint32_t> ids;
    gatherBuildingsInBox(minX, minZ, maxX, maxZ, ids);
    for (uint32_t id : ids) {
        graphs_.erase(id);
        dirtyQueue_.erase(std::remove(dirtyQueue_.begin(), dirtyQueue_.end(), id), dirtyQueue_.end());
    }
}

}  // namespace ag
