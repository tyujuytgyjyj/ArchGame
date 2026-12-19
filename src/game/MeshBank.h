// Procedural smooth meshes shared between the game (which builds them) and the renderer
// (which uploads them once and draws instances). Vertex colour alpha = glossiness.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Math.h"

namespace ag {

struct SmoothVertex {
    float px, py, pz;
    float nx, ny, nz;
    uint32_t color;   // RGBA8 (A = gloss)
};
static_assert(sizeof(SmoothVertex) == 28, "SmoothVertex layout");

struct SmoothMesh {
    std::string name;
    std::vector<SmoothVertex> v;
    std::vector<uint32_t> idx;
};

class MeshBank {
public:
    int add(SmoothMesh&& m) {
        meshes_.push_back(std::move(m));
        ++version_;
        return (int)meshes_.size() - 1;
    }
    int find(const std::string& name) const {
        for (size_t i = 0; i < meshes_.size(); ++i)
            if (meshes_[i].name == name) return (int)i;
        return -1;
    }
    const std::vector<SmoothMesh>& meshes() const { return meshes_; }
    uint32_t version() const { return version_; }
    int scatterBase = -1;   // first of the 7 beach scatter meshes (ScatterDraw::type order)

private:
    std::vector<SmoothMesh> meshes_;
    uint32_t version_ = 0;
};

// ---- builders (MeshGen.cpp)
uint32_t packColor(const Vec3& c, float gloss);
// Builds a mesh from a parametric surface: f(u,v) -> position, with smooth normals.
// u in [0,1] around (wraps when closedU), v in [0,1] along. nu x nv quads.
struct MeshBuilder {
    SmoothMesh m;
    void grid(int nu, int nv, bool closedU, const Vec3& color, float gloss, Vec3 (*f)(const void*, float, float), const void* ctx,
              bool flip = false);
    void finishNormals();   // recompute smooth normals from the triangles (shared vertices)
};
void buildScatterMeshes(MeshBank& bank);

}  // namespace ag
