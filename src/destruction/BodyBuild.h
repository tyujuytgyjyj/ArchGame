// Worker-side construction of dynamic voxel bodies: connected components,
// mass properties, greedy box decomposition for colliders, render meshes and
// the final Jolt shape. Everything here is pure CPU work with no shared state.
#pragma once

#include <memory>
#include <vector>

#include "core/Math.h"
#include "physics/Physics.h"
#include "voxel/Mesher.h"
#include "world/WorldData.h"

namespace ag {

struct MaterialTables {
    float density[256];       // kg/m3 (effective)
    float hardness[256];      // blast resistance 0..1
    float strength[256];      // structural strength 0..1
    float flammability[256];
    uint8_t sound[256];
    uint8_t debris[256];
    uint8_t material[256];
    uint32_t color[256];      // 0xAABBGGRR
    MeshMaterialLut lut;
    void build(const world::World& w);
};

// Dense voxel grid (no padding). Index x + sx*(z + sz*y).
struct VoxelGrid {
    int sx = 0, sy = 0, sz = 0;
    float vs = 0.125f;              // voxel size (m) - matches world::kVoxelSize
    std::vector<uint8_t> v;
    void resize(int x, int y, int z) { sx = x; sy = y; sz = z; v.assign((size_t)x * y * z, 0); }
    size_t index(int x, int y, int z) const { return (size_t)x + (size_t)sx * ((size_t)z + (size_t)sz * (size_t)y); }
    uint8_t at(int x, int y, int z) const {
        if (x < 0 || y < 0 || z < 0 || x >= sx || y >= sy || z >= sz) return 0;
        return v[index(x, y, z)];
    }
    uint8_t& ref(int x, int y, int z) { return v[index(x, y, z)]; }
    size_t count() const;
};

struct MassInfo {
    float mass = 0;           // kg
    Vec3 com;                 // metres, grid-local
    float inertia[9] = {};    // about COM, row-major 3x3
    uint32_t voxels = 0;
    uint8_t dominantPalette = 0;
};

struct BoxCollider { Vec3 center, half; };

// One finished piece: sub-grid placed at `offset` voxels inside the source grid.
struct BuiltPiece {
    VoxelGrid grid;
    int ox = 0, oy = 0, oz = 0;           // offset of grid in the source grid (voxels)
    MassInfo mass;
    MeshData mesh;
    std::vector<BoxCollider> boxes;
    JPH::ShapeRefC shape;                 // null for debris-only pieces
    bool debrisOnly = false;              // too small: becomes debris particles
};

struct BuildParams {
    int maxBoxes = 48;
    int minBodyVoxels = 16;
    bool splitComponents = true;
};

// Labels 6-connected components of `src` and builds one BuiltPiece per component.
void buildPieces(const VoxelGrid& src, const MaterialTables& mt, const BuildParams& p, std::vector<BuiltPiece>& out);

// Utilities (exposed for tests)
MassInfo computeMass(const VoxelGrid& g, const MaterialTables& mt);
void decomposeBoxes(const VoxelGrid& g, int maxBoxes, std::vector<BoxCollider>& out);
JPH::ShapeRefC makeBodyShape(const std::vector<BoxCollider>& boxes, const MassInfo& m);
void meshGrid(const VoxelGrid& g, const MeshMaterialLut& lut, MeshData& out);

}  // namespace ag
