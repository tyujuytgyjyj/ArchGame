// Greedy voxel mesher with per-vertex ambient occlusion.
// Works on any dense grid padded by one voxel on each side, so it is used for
// static world chunks, dynamic voxel bodies and props alike. Runs on workers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ag {

// 8-byte vertex (DXGI_FORMAT_R16G16B16A16_UINT):
//   x, y, z  : corner position in voxel units relative to the grid origin
//   w        : bits 0-2 normal (0 +x,1 -x,2 +y,3 -y,4 +z,5 -z), bits 3-4 AO (0 dark .. 3 open),
//              bits 8-15 palette index
struct MeshVertex {
    uint16_t x, y, z, w;
};

struct MeshData {
    std::vector<MeshVertex> verts;
    std::vector<uint32_t> idx;     // opaque triangles first, then translucent ones
    uint32_t opaqueIndexCount = 0;
    uint32_t quads = 0;
    void clear() { verts.clear(); idx.clear(); opaqueIndexCount = 0; quads = 0; }
};

// Per palette index: 0 = air, 1 = opaque, 2 = translucent.
struct MeshMaterialLut {
    uint8_t kind[256];
};

// grid: (sx+2)*(sy+2)*(sz+2) palette values, index (x+1) + (sx+2)*((z+1) + (sz+2)*(y+1)).
// Faces are only emitted for interior voxels (the padding gives neighbour info).
// Faces are CCW when seen from outside (renderer uses FrontCounterClockwise = TRUE).
// collision = true: merge every solid face that touches air regardless of palette/AO
// (used to build compact physics triangle meshes; all indices are 'opaque').
void greedyMesh(const uint8_t* grid, int sx, int sy, int sz, const MeshMaterialLut& lut, MeshData& out,
                bool collision = false);

inline size_t paddedIndex(int x, int y, int z, int sx, int sz) {
    return (size_t)(x + 1) + (size_t)(sx + 2) * ((size_t)(z + 1) + (size_t)(sz + 2) * (size_t)(y + 1));
}

}  // namespace ag
