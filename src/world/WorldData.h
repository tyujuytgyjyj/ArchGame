// WorldData: loader for the generated city (see docs/WORLD_FORMAT.md).
// Pure C++17 + miniz. No graphics or platform dependencies, so it can be used by
// the engine, the streaming worker threads and offline tools alike.
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace world {

constexpr float kVoxelSize = 0.125f;
inline float gVoxelSize = kVoxelSize;   // active world voxel size in metres (0.125 m default, 0.10 m for Teardown worlds)
constexpr int kChunkDim = 32;
constexpr int kChunkVoxels = kChunkDim * kChunkDim * kChunkDim;  // 32768
constexpr int kRegionChunks = 8;                                  // 8 x 8 chunk columns = 32 m at 12.5 cm

// Linear index inside a chunk: x fastest, then z, then y.
inline int chunkIndex(int x, int y, int z) { return x + kChunkDim * (z + kChunkDim * y); }

enum Material : uint8_t {
    MAT_AIR = 0, MAT_CONCRETE, MAT_REINFORCED_CONCRETE, MAT_BRICK, MAT_GLASS, MAT_STEEL, MAT_WOOD,
    MAT_PLASTER, MAT_STONE, MAT_ROOF_TILE, MAT_METAL_SHEET, MAT_ASPHALT, MAT_FOLIAGE, MAT_RUBBER_PLASTIC,
    MAT_FOUNDATION, MAT_LIGHT, MAT_SOIL, MAT_FABRIC, MAT_WATER_DECOR, MAT_TILE,
    MAT_CRUDE_OIL, MAT_PIPE_STEEL, MAT_FLAMMABLE_FUEL,
    MAT_WOOD_PANEL, MAT_STEEL_TUBE, MAT_FOAM_CUSHION, MAT_LEATHER, MAT_CERAMIC,
    MAT_PLASTIC_CASING, MAT_PAPER_BOOKS, MAT_LAMINATE, MAT_CARDBOARD, MAT_TEXTILE_THIN, MAT_PLASTIC_THIN,
    MAT_COUNT
};

enum PaletteFlags : uint8_t { PAL_TRANSLUCENT = 1, PAL_NIGHT_LIGHT = 2, PAL_ALWAYS_EMISSIVE = 4, PAL_WATER = 8 };

struct MaterialInfo {
    uint8_t id = 0;
    std::string name;
    float density = 0, hardness = 0, strength = 0, flammability = 0;   // kg/m3, 0..1, 0..1, 0..1
    uint8_t soundClass = 0, debris = 0;
};

struct PaletteEntry {
    uint8_t material = 0, r = 0, g = 0, b = 0, emissive = 0, roughness = 255, flags = 0;
    std::string name;
};

enum Surface : uint8_t {
    SURF_GRASS, SURF_SAND, SURF_ROCK, SURF_DIRT, SURF_FOREST, SURF_ASPHALT, SURF_SIDEWALK, SURF_SEABED,
    SURF_RIVERBED, SURF_PARK, SURF_PLAZA, SURF_RUNWAY, SURF_SCRUB
};

struct Terrain {
    int n = 0;                       // samples per side
    float spacing = 2.0f, originX = 0, originZ = 0, heightScale = 0.01f, heightOffset = 0, seaLevel = 0;
    std::vector<uint16_t> heights;   // [z * n + x]
    std::vector<uint8_t> surface;    // [z * n + x]
    float sampleHeight(int ix, int iz) const;
    float heightAt(float x, float z) const;        // bilinear, metres
    uint8_t surfaceAt(float x, float z) const;     // nearest sample
};

enum RoadKind : uint8_t { ROAD_HIGHWAY, ROAD_ARTERIAL, ROAD_AVENUE, ROAD_LOCAL, ROAD_RUNWAY, ROAD_TAXIWAY };
struct RoadPoint { float x, y, z; uint32_t flags; };   // flags bit0 = on a voxel bridge deck
struct Road {
    uint32_t id; uint8_t kind, axis;                   // axis 0: runs along x, 1: along z
    float width, sidewalk; uint32_t firstPoint, pointCount;
};
struct Intersection { float x, y, z, sizeX, sizeZ; uint32_t roadA, roadB; };
struct Pad { uint8_t kind; float x0, z0, x1, z1, y; };  // kind 0 apron, 1 helipad, 2 shoulder, 3 plaza

enum BuildingKind : uint8_t {
    BK_TOWER, BK_OFFICE, BK_APARTMENT, BK_HOUSE, BK_SHOP, BK_WAREHOUSE, BK_HANGAR, BK_ATC_TOWER, BK_HQ,
    BK_FUEL_TANK, BK_ICBM_PAD, BK_PIER, BK_BRIDGE, BK_COUNT
};
struct Building {
    uint32_t id; uint8_t kind, zone, front, floors;
    int32_t origin[3];                  // world voxel coords of the building-local origin
    int32_t aabbMin[3], aabbMax[3];     // world voxel bounds of all its voxels (max exclusive)
    float x0, z0, x1, z1, baseY, foundY, topY;
    uint32_t lodFirst; uint16_t lodCount, flags;
};
struct LodBox { float min[3], max[3]; uint8_t palette, glassPct; uint16_t buildingLow16; };

enum PropFlags : uint16_t { PROP_STATIC = 1, PROP_DYNAMIC = 2, PROP_TRAFFIC = 4, PROP_FLOATING = 8, PROP_PARKED = 16 };
struct PropTemplate {
    std::string name;
    float voxelSize = 0.0625f;
    uint16_t sx = 0, sy = 0, sz = 0, flags = 0;
    float pivotX = 0, pivotZ = 0;       // voxel coords of the placement point (at y = 0)
    uint32_t solid = 0;
    std::vector<uint8_t> voxels;        // [y][z][x], x fastest
    uint8_t at(int x, int y, int z) const { return voxels[(size_t)x + (size_t)sx * ((size_t)z + (size_t)sz * (size_t)y)]; }
};
struct PropInstance { uint16_t templateId, flags; float x, y, z, yaw; uint32_t seed; };
struct Scatter { uint8_t type; float x, y, z, yaw, scale; };   // 0 shell 1 seaweed 2 pebble 3 driftwood 4 flowers 5 grass 6 rock
struct Poi { std::string name; float x, y, z, yaw; };
struct MissionSite { uint8_t zone; uint32_t building; float x, y, z; };

struct RegionInfo {
    int32_t rx = 0, rz = 0;
    uint64_t offset = 0;
    uint32_t compSize = 0, rawSize = 0, chunkCount = 0, solid = 0;
};

struct Chunk {
    int16_t cx = 0, cy = 0, cz = 0;
    uint32_t solid = 0;
    std::array<uint8_t, kChunkVoxels> v{};   // palette indices
};

struct DecodedRegion {
    int32_t rx = 0, rz = 0;
    uint32_t solid = 0;
    uint64_t storedChecksum = 0, computedChecksum = 0;
    std::vector<Chunk> chunks;
};

uint64_t chunkHash(const uint8_t* v);                    // must match citygen voxio.chunk_hash
uint64_t chunkKey(int cx, int cy, int cz);               // must match citygen voxio.chunk_key
bool rleDecode(const uint8_t* src, size_t srcSize, uint8_t* dst, size_t dstCount);
bool inflateZlib(const uint8_t* src, size_t srcSize, std::vector<uint8_t>& dst, size_t expectedSize);

// Random-access reader for voxels.pak. loadRegion is thread-safe.
class VoxelPak {
public:
    ~VoxelPak();
    bool open(const std::string& path, std::string& err);
    const std::vector<RegionInfo>& regions() const { return regions_; }
    bool loadRegion(const RegionInfo& r, DecodedRegion& out, std::string& err) const;
    int findRegion(int rx, int rz) const;   // index into regions() or -1
    float voxelSize = kVoxelSize;
private:
    std::FILE* f_ = nullptr;
    mutable std::mutex mtx_;
    std::vector<RegionInfo> regions_;
};

struct Manifest {
    uint32_t version = 0, seed = 0, chunkDim = 0, regionChunks = 0, buildings = 0, regions = 0, chunks = 0;
    uint32_t propTemplates = 0, propInstances = 0;
    float voxelSize = 0, seaLevel = 0;
    uint64_t solidVoxels = 0;
    std::string generator;
};

struct World {
    std::string dir;
    Manifest manifest;
    std::vector<MaterialInfo> materials;
    std::array<PaletteEntry, 256> palette;
    Terrain terrain;
    std::vector<Road> roads;
    std::vector<RoadPoint> roadPoints;
    std::vector<Intersection> intersections;
    std::vector<Pad> pads;
    std::vector<Building> buildings;
    std::vector<LodBox> lodBoxes;
    std::vector<PropTemplate> propTemplates;
    std::vector<PropInstance> props;
    std::vector<Scatter> scatter;
    std::vector<Poi> pois;
    std::vector<MissionSite> missionSites;
    VoxelPak pak;
    uint32_t materialsVersion = 1;
    uint32_t rawMaterialCount = 0;
    bool hasExtendedFurnitureMaterials = false;

    const Poi* findPoi(const std::string& name) const;
    const MaterialInfo& materialOf(uint8_t paletteIndex) const { return materials[palette[paletteIndex].material]; }
};

// Loads everything except the voxel regions themselves (those stream through world.pak).
bool loadWorld(const std::string& dir, World& w, std::string& err);

bool loadPropTemplates(const std::string& path, std::vector<PropTemplate>& out, std::string& err);
void extendFurnitureMaterials(World& w);

}  // namespace world
