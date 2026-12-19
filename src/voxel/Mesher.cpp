#include "voxel/Mesher.h"

#include <cstddef>
#include <cstring>
#include <utility>

namespace ag {

namespace {

inline int vertexAO(bool s1, bool s2, bool c) { return (s1 && s2) ? 0 : 3 - ((int)s1 + (int)s2 + (int)c); }

}  // namespace

void greedyMesh(const uint8_t* grid, int sx, int sy, int sz, const MeshMaterialLut& lut, MeshData& out, bool collision) {
    out.clear();
    const int dims[3] = {sx, sy, sz};
    const ptrdiff_t SX = sx + 2, SZ = sz + 2;
    const ptrdiff_t stride[3] = {1, SX * SZ, SX};          // x, y, z
    const ptrdiff_t origin = stride[0] + stride[1] + stride[2];   // interior (0,0,0)
    const uint8_t* kind = lut.kind;
    std::vector<uint32_t> idxTrans;
    std::vector<uint32_t> mask;

    for (int a = 0; a < 3; ++a) {
        const int u = (a + 1) % 3, v = (a + 2) % 3;   // u x v = +a
        const int du = dims[u], dv = dims[v], da = dims[a];
        const ptrdiff_t sa = stride[a], su = stride[u], sv = stride[v];
        mask.assign((size_t)du * dv, 0);
        for (int sgn = 1; sgn >= -1; sgn -= 2) {
            const int normalId = a * 2 + (sgn > 0 ? 0 : 1);
            const ptrdiff_t front = sgn * sa;
            for (int k = 0; k < da; ++k) {
                bool any = false;
                for (int j = 0; j < dv; ++j) {
                    const uint8_t* row = grid + origin + k * sa + j * sv;
                    uint32_t* mrow = &mask[(size_t)j * du];
                    for (int i = 0; i < du; ++i) {
                        const uint8_t* p = row + i * su;
                        const uint8_t self = *p;
                        if (!self) { mrow[i] = 0; continue; }
                        const uint8_t* q = p + front;
                        const uint8_t ks = kind[self], kn = kind[*q];
                        bool visible = collision ? (kn == 0) : ((kn == 0) || (kn == 2 && ks == 1));
                        if (!visible) { mrow[i] = 0; continue; }
                        any = true;
                        if (collision) { mrow[i] = (1u << 16) | (0xFFu << 8); continue; }
                        uint32_t key = (uint32_t)self | (1u << 16);
                        if (ks == 1) {
                            // AO from the layer in front of the face: corners (-u-v), (+u-v), (+u+v), (-u+v)
                            const bool sum = kind[q[-su]] == 1, sup = kind[q[su]] == 1;
                            const bool svm = kind[q[-sv]] == 1, svp = kind[q[sv]] == 1;
                            const bool c00 = kind[q[-su - sv]] == 1, c10 = kind[q[su - sv]] == 1;
                            const bool c11 = kind[q[su + sv]] == 1, c01 = kind[q[-su + sv]] == 1;
                            const int ao0 = vertexAO(sum, svm, c00), ao1 = vertexAO(sup, svm, c10);
                            const int ao2 = vertexAO(sup, svp, c11), ao3 = vertexAO(sum, svp, c01);
                            key |= (uint32_t)ao0 << 8 | (uint32_t)ao1 << 10 | (uint32_t)ao2 << 12 | (uint32_t)ao3 << 14;
                        } else {
                            key |= 0xFFu << 8;   // translucent: no AO
                        }
                        mrow[i] = key;
                    }
                }
                if (!any) continue;
                // greedy merge
                for (int j = 0; j < dv; ++j) {
                    for (int i = 0; i < du;) {
                        uint32_t key = mask[(size_t)j * du + i];
                        if (!key) { ++i; continue; }
                        int w = 1;
                        while (i + w < du && mask[(size_t)j * du + i + w] == key) ++w;
                        int h = 1;
                        for (; j + h < dv; ++h) {
                            const uint32_t* r = &mask[(size_t)(j + h) * du + i];
                            bool ok = true;
                            for (int t = 0; t < w; ++t)
                                if (r[t] != key) { ok = false; break; }
                            if (!ok) break;
                        }
                        for (int hh = 0; hh < h; ++hh) std::memset(&mask[(size_t)(j + hh) * du + i], 0, sizeof(uint32_t) * w);

                        const uint8_t pal = (uint8_t)(key & 0xFF);
                        int ao[4] = {(int)(key >> 8) & 3, (int)(key >> 10) & 3, (int)(key >> 12) & 3, (int)(key >> 14) & 3};
                        const int plane = k + (sgn > 0 ? 1 : 0);
                        const int cu0[4] = {i, i + w, i + w, i}, cv0[4] = {j, j, j + h, j + h};
                        uint32_t base = (uint32_t)out.verts.size();
                        for (int c = 0; c < 4; ++c) {
                            int pos[3];
                            pos[a] = plane; pos[u] = cu0[c]; pos[v] = cv0[c];
                            MeshVertex mv;
                            mv.x = (uint16_t)pos[0]; mv.y = (uint16_t)pos[1]; mv.z = (uint16_t)pos[2];
                            mv.w = (uint16_t)(normalId | (ao[c] << 3) | (pal << 8));
                            out.verts.push_back(mv);
                        }
                        // corner order (u0v0, u1v0, u1v1, u0v1) is CCW for +a; reverse for -a.
                        // Diagonal flip keeps AO gradients symmetric.
                        bool flip = (ao[0] + ao[2]) < (ao[1] + ao[3]);
                        uint32_t tri[6];
                        if (!flip) { tri[0] = 0; tri[1] = 1; tri[2] = 2; tri[3] = 0; tri[4] = 2; tri[5] = 3; }
                        else { tri[0] = 1; tri[1] = 2; tri[2] = 3; tri[3] = 1; tri[4] = 3; tri[5] = 0; }
                        if (sgn < 0) { std::swap(tri[1], tri[2]); std::swap(tri[4], tri[5]); }
                        std::vector<uint32_t>& dst = (!collision && lut.kind[pal] == 2) ? idxTrans : out.idx;
                        for (uint32_t t : tri) dst.push_back(base + t);
                        out.quads++;
                        i += w;
                    }
                }
            }
        }
    }
    out.opaqueIndexCount = (uint32_t)out.idx.size();
    out.idx.insert(out.idx.end(), idxTrans.begin(), idxTrans.end());
}

}  // namespace ag
