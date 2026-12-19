// Worker-side construction of a segmented collapse assembly.
//
// A building (or the part of it above a failed storey) that loses its support is not turned into one
// giant rigid body. It is cut into storey x bay segments - a slab with the columns, walls and beams of
// the storey above it, over a part of the plan - and every pair of segments that touch is joined by a
// breakable joint whose strength comes from the material and the geometry of the interface (the area,
// the centroid and the second moments of the voxel faces the two segments share).
//
// This file only does the voxel work (labelling, merging slivers, interface measurement, body pieces);
// the joints themselves live in Destruction (SegmentJoints.cpp), where they are Jolt constraints read
// back after every physics step.
#pragma once

#include <vector>

#include "destruction/BodyBuild.h"

namespace ag {

struct SegBuildInput {
    VoxelGrid grid;                         // the region, grid-local voxels
    std::vector<int> yEdges, xEdges, zEdges;   // segment boundaries: ascending, first 0, last = grid size
    // sx * sz (index x + sx * z): static solid directly under grid y = 0 that may carry the region
    // (the remaining supports of the storey below the failure). Empty = nothing holds it from below.
    std::vector<uint8_t> baseSolid;
    int minSegVoxels = 400;                 // smaller components are merged into their strongest neighbour
    BuildParams bp;
};

// One joint: the voxel faces two components share across one axis.
struct SegInterface {
    int a = -1, b = -1;        // components; a = -1: the static world under the region
    int axis = 1;              // the normal: 0 x, 1 y, 2 z. a is on the minus side, b on the plus side
    uint32_t faces = 0;
    double sum[3] = {0, 0, 0};       // sum of face centres (grid-local voxel units)
    double sq[3] = {0, 0, 0};        // sum of squared face-centre coordinates
    double sigT = 0, sigC = 0, tau = 0;   // per-face strengths summed (Pa): tension / bending, compression, shear
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};   // extents of the face centres
};

struct SegComponent {
    BuiltPiece piece;          // piece.ox / oy / oz relative to the input grid
    int band = 0, tile = 0;
    int crushY = -1;           // piece-grid voxel y where its vertical members start (above its slab); -1 = none
    uint32_t voxels = 0;
    // The storey's columns and walls at their narrowest: the load-bearing voxels of the layer above its slab with the
    // fewest of them. A storey crushes, buckles or racks there, not at the wide beam / slab interface on top of it,
    // so the vertical joint over this component takes its compression and bending section from here.
    // (axis = 1, a = b = this component; faces = 0: no vertical members at all)
    SegInterface waist;
};

struct SegBuildOutput {
    std::vector<SegComponent> comps;
    std::vector<SegInterface> joints;
    uint32_t mergedSlivers = 0;
    double ms[4] = {};         // labelling, merging + interfaces, pieces, total
};

void buildSegmentAssembly(const SegBuildInput& in, const MaterialTables& mt, SegBuildOutput& out);

// Strengths a voxel of this palette brings to a joint (Pa). Non-structural material brings next to nothing.
struct JointStrength { float tensile, compressive, shear; };
JointStrength jointStrength(const MaterialTables& mt, uint8_t pal);

}  // namespace ag
