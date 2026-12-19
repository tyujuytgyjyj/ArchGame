#include "fx/VolumeSmoke.h"

#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace ag {

namespace {

constexpr int kB = 8;   // brick edge in cells

inline double nowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline int popcount64(uint64_t v) {
#if defined(__GNUC__) || defined(__clang__)
    return __builtin_popcountll(v);
#else
    int c = 0; while (v) { v &= v - 1; ++c; } return c;
#endif
}
inline float hash31(int x, int y, int z) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return (h & 0xFFFFu) / 32767.5f - 1.0f;
}
inline float smooth(float t) { return t * t * (3.0f - 2.0f * t); }
float vnoise(float x, float y, float z) {
    int ix = (int)std::floor(x), iy = (int)std::floor(y), iz = (int)std::floor(z);
    float fx = smooth(x - (float)ix), fy = smooth(y - (float)iy), fz = smooth(z - (float)iz);
    float c[2][2][2];
    for (int a = 0; a < 2; ++a) for (int b = 0; b < 2; ++b) for (int d = 0; d < 2; ++d) c[a][b][d] = hash31(ix + a, iy + b, iz + d);
    float x00 = c[0][0][0] + (c[1][0][0] - c[0][0][0]) * fx, x10 = c[0][1][0] + (c[1][1][0] - c[0][1][0]) * fx;
    float x01 = c[0][0][1] + (c[1][0][1] - c[0][0][1]) * fx, x11 = c[0][1][1] + (c[1][1][1] - c[0][1][1]) * fx;
    float y0 = x00 + (x10 - x00) * fy, y1 = x01 + (x11 - x01) * fy;
    return y0 + (y1 - y0) * fz;
}

// kind properties: which channel it travels in, how hot it starts, how dark it is, how it settles
struct KindSpec { int channel; float heat; float soot; float rgb[3]; float expand; float tint; };
const KindSpec kKinds[(int)SmokeKind::Count] = {
    /* Explosion    */ {0, 1.6f, 0.80f, {0.16f, 0.15f, 0.14f}, 1.0f, 0.0f},
    /* ConcreteDust */ {1, 0.0f, 0.00f, {0.62f, 0.60f, 0.56f}, 0.0f, 0.0f},
    /* WoodSmoke    */ {0, 0.5f, 0.35f, {0.42f, 0.38f, 0.33f}, 0.0f, 0.0f},
    /* GlassDust    */ {2, 0.0f, 0.00f, {0.88f, 0.92f, 0.95f}, 0.0f, 0.0f},
    /* FireSmoke    */ {0, 1.1f, 0.95f, {0.07f, 0.07f, 0.07f}, 0.0f, 0.0f},
    /* BrickDust    */ {1, 0.0f, 0.00f, {0.58f, 0.40f, 0.31f}, 0.0f, 1.0f},   // coarse dust with the red-brown of fired clay
};

const SmokeQualityParams kPresets[3] = {
    // cell, nx ny nz, iters, domains, step, vorticity, budget, march, noise
    {1.00f, 64, 56, 64, 8, 2, 1.0f / 20.0f, false, 24000, 24, 0.20f},   // LOW: 1 m cells, 55k cells per domain
    {0.75f, 80, 64, 80, 12, 3, 1.0f / 30.0f, true, 90000, 40, 0.35f},    // MEDIUM: 0.75 m cells, 131k cells
    {0.50f, 112, 72, 112, 18, 3, 1.0f / 30.0f, true, 260000, 64, 0.55f},   // HIGH: 0.5 m cells, 442k cells
};

}  // namespace

struct VolumeSmoke::Domain {
    Vec3 origin;
    float h = 1.0f;
    int nx = 0, ny = 0, nz = 0, bx = 0, by = 0, bz = 0;
    std::vector<float> gas, soot, temp, coarse, fine, brick;   // cell centred (brick: the part of the coarse dust that is red-brown brick dust)
    std::vector<float> t0, t1;                                  // scratch (cell)
    std::vector<float> u, v, w, u2, v2, w2;                     // faces
    std::vector<float> q, src;                                  // pressure, divergence source
    std::vector<float> qn, nsoot, ntemp;                        // scratch kept between steps (no per-step allocation)
    std::vector<Vec3> wv;
    std::vector<uint8_t> fb;                                    // blocked faces: bit0..2 lower u,v,w; bit3..5 upper u,v,w at the domain edge
    std::vector<uint8_t> mask;                                  // bit0 solid, bit1 blockX, bit2 blockY, bit3 blockZ
    std::vector<uint8_t> maskOk;                                // per brick
    std::vector<uint8_t> act, act2;                             // per brick
    uint32_t version = 1;
    float idle = 0.0f;
    bool sourceActive = false;

    size_t cells() const { return (size_t)nx * ny * nz; }
    size_t ci(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
    size_t ui(int i, int j, int k) const { return ((size_t)k * ny + j) * (nx + 1) + i; }
    size_t vi(int i, int j, int k) const { return ((size_t)k * (ny + 1) + j) * nx + i; }
    size_t wi(int i, int j, int k) const { return ((size_t)k * ny + j) * nx + i; }
    int bIdx(int bi, int bj, int bk) const { return (bk * by + bj) * bx + bi; }
    bool inside(int i, int j, int k) const { return i >= 0 && j >= 0 && k >= 0 && i < nx && j < ny && k < nz; }
    size_t bytes() const {
        size_t c = cells();
        return c * (sizeof(float) * (6 + 2 + 3) + 1) + ((size_t)(nx + 1) * ny * nz + (size_t)nx * (ny + 1) * nz + (size_t)nx * ny * (nz + 1)) * sizeof(float) * 2;
    }
};

const SmokeQualityParams& VolumeSmoke::preset(SmokeQuality q) { return kPresets[(int)q]; }
const float* VolumeSmoke::kindColor(SmokeKind k) { return kKinds[(int)k].rgb; }

VolumeSmoke::VolumeSmoke(SmokeQuality q, float voxelSize) : quality_(q), qp_(kPresets[(int)q]), voxelSize_(voxelSize) {}
VolumeSmoke::~VolumeSmoke() { clear(); }

void VolumeSmoke::clear() {
    for (Domain* d : domains_) delete d;
    domains_.clear();
    stats_ = VolumeSmokeStats();
    accum_ = 0.0f;
}

void VolumeSmoke::setQuality(SmokeQuality q) {
    clear();
    quality_ = q;
    qp_ = kPresets[(int)q];
}

void VolumeSmoke::bindWorld(const VoxelWorld* world, const TerrainSystem* terrain) {
    world_ = world;
    solid_ = [world](int x, int y, int z) { return world->get(x, y, z) != 0; };
    chunk_ = [world](int cx, int cy, int cz) -> const uint8_t* { auto it = world->chunks().find(chunkKey(cx, cy, cz)); return it != world->chunks().end() && it->second->solid ? it->second->v : nullptr; };
    ground_ = [terrain](float x, float z) { return terrain->height(x, z); };
}

void VolumeSmoke::syncEdits() {
    if (!world_) return;
    std::vector<uint64_t> edited;
    world_->takeEdited(edited);
    for (uint64_t k : edited) {
        int cx, cy, cz;
        unpackVoxel(k, cx, cy, cz);
        const float s = CH * voxelSize_;
        notifyCarved(Vec3(cx * s, cy * s, cz * s), Vec3((cx + 1) * s, (cy + 1) * s, (cz + 1) * s));
    }
}

void VolumeSmoke::update(float dt, const Vec3& wind) {
    if (!enabled_) return;
    syncEdits();
    step(dt, wind);
}

bool VolumeSmoke::active() const { return !domains_.empty(); }

VolumeSmoke::Domain* VolumeSmoke::domainFor(const Vec3& p, bool create) {
    const float margin = 3.0f * qp_.cellM;
    for (Domain* d : domains_) {
        Vec3 mn = d->origin, mx = d->origin + Vec3(d->nx * d->h, d->ny * d->h, d->nz * d->h);
        if (p.x >= mn.x + margin && p.x <= mx.x - margin && p.y >= mn.y + margin * 0.5f && p.y <= mx.y - margin && p.z >= mn.z + margin && p.z <= mx.z - margin) return d;
    }
    if (!create) return nullptr;
    if ((int)domains_.size() >= qp_.maxDomains) {
        // All windows are in use. A point near one of them is put into it (clamped inside); only a point far from every window
        // recycles the window with the least smoke in it.
        Domain* nearest = nullptr; float nd = 1e30f;
        for (Domain* d : domains_) {
            const Vec3 mn = d->origin, mx = d->origin + Vec3(d->nx * d->h, d->ny * d->h, d->nz * d->h);
            const float dx = std::max({mn.x - p.x, 0.0f, p.x - mx.x}), dy = std::max({mn.y - p.y, 0.0f, p.y - mx.y}), dz = std::max({mn.z - p.z, 0.0f, p.z - mx.z});
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (dist < nd) { nd = dist; nearest = d; }
        }
        // (a point only a few cells outside a window is put into it, clamped; a farther one gets a window of its own - it used to be moved by up to 0.6 window widths, ~38 m)
        if (nearest && nd < 4.0f * nearest->h) return nearest;
        size_t worst = 0; double wm = 1e30;
        for (size_t i = 0; i < domains_.size(); ++i) {
            double m = massIn(domains_[i]->origin, domains_[i]->origin + Vec3(domains_[i]->nx * domains_[i]->h, domains_[i]->ny * domains_[i]->h, domains_[i]->nz * domains_[i]->h));
            if (m < wm) { wm = m; worst = i; }
        }
        {   // the smoke still in the window that is given up is booked as dissipated, so the books stay exact
            const Domain* g = domains_[worst];
            const double cv = (double)g->h * g->h * g->h;
            double m = 0.0;
            for (size_t c = 0; c < g->cells(); ++c) m += ((double)g->gas[c] + g->coarse[c] + g->fine[c]) * cv;
            stats_.massDissipated += m;
        }
        delete domains_[worst];
        domains_.erase(domains_.begin() + (long)worst);
    }
    Domain* d = new Domain();
    d->h = qp_.cellM; d->nx = qp_.nx; d->ny = qp_.ny; d->nz = qp_.nz;
    d->bx = (d->nx + kB - 1) / kB; d->by = (d->ny + kB - 1) / kB; d->bz = (d->nz + kB - 1) / kB;
    const float bs = kB * d->h;
    d->origin = Vec3(std::floor((p.x - 0.5f * d->nx * d->h) / bs) * bs, std::floor((p.y - 0.15f * d->ny * d->h) / bs) * bs, std::floor((p.z - 0.5f * d->nz * d->h) / bs) * bs);
    const size_t c = d->cells();
    for (auto* f : {&d->gas, &d->soot, &d->temp, &d->coarse, &d->fine, &d->brick, &d->t0, &d->t1, &d->q, &d->src, &d->qn, &d->nsoot, &d->ntemp}) f->assign(c, 0.0f);
    d->wv.assign(c, Vec3());
    d->fb.assign(c, 0);
    d->u.assign((size_t)(d->nx + 1) * d->ny * d->nz, 0.0f); d->u2 = d->u;
    d->v.assign((size_t)d->nx * (d->ny + 1) * d->nz, 0.0f); d->v2 = d->v;
    d->w.assign((size_t)d->nx * d->ny * (d->nz + 1), 0.0f); d->w2 = d->w;
    d->mask.assign(c, 0);
    const int nb = d->bx * d->by * d->bz;
    d->maskOk.assign((size_t)nb, 0); d->act.assign((size_t)nb, 0); d->act2.assign((size_t)nb, 0);
    domains_.push_back(d);
    return d;
}

// --------------------------------------------------------------------------------------------- geometry coupling

void VolumeSmoke::refreshMask(Domain& d, int brick) {
    const int bk = brick / (d.bx * d.by), bj = (brick / d.bx) % d.by, bi = brick % d.bx;
    const int n = std::max(1, (int)std::lround(d.h / voxelSize_));   // voxels per cell edge
    const int nn = std::min(n, 8);                                   // (coverage bitsets are 8 x 8)
    // Fast path: a brick whose voxels lie only in empty / unloaded chunks (open air, the usual case) has no solid cells at all.
    bool brickEmpty = false;
    if (chunk_) {
        const int i0 = bi * kB, j0 = bj * kB, k0 = bk * kB;
        const int vlo[3] = {(int)std::floor((d.origin.x + i0 * d.h) / voxelSize_ + 0.5f) - 1, (int)std::floor((d.origin.y + j0 * d.h) / voxelSize_ + 0.5f) - 1, (int)std::floor((d.origin.z + k0 * d.h) / voxelSize_ + 0.5f) - 1};
        const int vhi[3] = {(int)std::floor((d.origin.x + (i0 + kB) * d.h) / voxelSize_ + 0.5f) + nn, (int)std::floor((d.origin.y + (j0 + kB) * d.h) / voxelSize_ + 0.5f) + nn, (int)std::floor((d.origin.z + (k0 + kB) * d.h) / voxelSize_ + 0.5f) + nn};
        brickEmpty = true;
        for (int cz = floorDiv(vlo[2], CH); cz <= floorDiv(vhi[2], CH) && brickEmpty; ++cz)
            for (int cy = floorDiv(vlo[1], CH); cy <= floorDiv(vhi[1], CH) && brickEmpty; ++cy)
                for (int cx = floorDiv(vlo[0], CH); cx <= floorDiv(vhi[0], CH); ++cx)
                    if (chunk_(cx, cy, cz)) { brickEmpty = false; break; }
    }
    // closed doors (and other solid that is not voxels) overlapping this brick
    std::vector<VoxBox> here;
    if (!blockers_.empty()) {
        const int i0 = bi * kB, j0 = bj * kB, k0 = bk * kB;
        const int lo[3] = {(int)std::floor((d.origin.x + i0 * d.h) / voxelSize_) - 1, (int)std::floor((d.origin.y + j0 * d.h) / voxelSize_) - 1, (int)std::floor((d.origin.z + k0 * d.h) / voxelSize_) - 1};
        const int hi[3] = {(int)std::floor((d.origin.x + (i0 + kB) * d.h) / voxelSize_) + nn + 1, (int)std::floor((d.origin.y + (j0 + kB) * d.h) / voxelSize_) + nn + 1, (int)std::floor((d.origin.z + (k0 + kB) * d.h) / voxelSize_) + nn + 1};
        for (const VoxBox& b : blockers_)
            if (b.x1 > lo[0] && b.x0 < hi[0] && b.y1 > lo[1] && b.y0 < hi[1] && b.z1 > lo[2] && b.z0 < hi[2]) here.push_back(b);
        if (!here.empty()) brickEmpty = false;
    }
    int lcx = 1 << 30, lcy = 0, lcz = 0; const uint8_t* lp = nullptr;
    auto vox = [&](int x, int y, int z) -> bool {
        for (const VoxBox& b : here)
            if (x >= b.x0 && x < b.x1 && y >= b.y0 && y < b.y1 && z >= b.z0 && z < b.z1) return true;
        if (!chunk_) return solid_(x, y, z);
        const int cx = floorDiv(x, CH), cy = floorDiv(y, CH), cz = floorDiv(z, CH);
        if (cx != lcx || cy != lcy || cz != lcz) { lcx = cx; lcy = cy; lcz = cz; lp = chunk_(cx, cy, cz); }
        return lp && lp[(x - cx * CH) + CH * ((z - cz * CH) + CH * (y - cy * CH))] != 0;
    };
    for (int k = bk * kB; k < std::min(d.nz, (bk + 1) * kB); ++k)
        for (int j = bj * kB; j < std::min(d.ny, (bj + 1) * kB); ++j)
            for (int i = bi * kB; i < std::min(d.nx, (bi + 1) * kB); ++i) {
                uint8_t m = 0;
                const float cx = d.origin.x + i * d.h, cy = d.origin.y + j * d.h, cz = d.origin.z + k * d.h;
                if (ground_ && cy + 0.5f * d.h <= ground_(cx + 0.5f * d.h, cz + 0.5f * d.h) + 0.02f) m |= 1;
                if (solid_ && !(m & 1) && !brickEmpty) {
                    const int vx0 = (int)std::floor(cx / voxelSize_ + 0.5f), vy0 = (int)std::floor(cy / voxelSize_ + 0.5f), vz0 = (int)std::floor(cz / voxelSize_ + 0.5f);
                    uint64_t covX = 0, covY = 0, covZ = 0;   // which columns along each axis hold at least one solid voxel
                    int cnt = 0;
                    for (int c = 0; c < nn; ++c)
                        for (int b = 0; b < nn; ++b)
                            for (int a = 0; a < nn; ++a)
                                if (vox(vx0 + a, vy0 + b, vz0 + c)) {
                                    ++cnt;
                                    covX |= 1ull << (b * 8 + c);
                                    covY |= 1ull << (a * 8 + c);
                                    covZ |= 1ull << (a * 8 + b);
                                }
                    if (cnt) {
                        const int area = nn * nn;
                        if (cnt * 2 >= nn * nn * nn) m |= 1;
                        if (popcount64(covX) * 100 >= area * 85) m |= 2;
                        if (popcount64(covY) * 100 >= area * 85) m |= 4;
                        if (popcount64(covZ) * 100 >= area * 85) m |= 8;
                    }
                }
                d.mask[d.ci(i, j, k)] = m;
            }
    d.maskOk[(size_t)brick] = 1;
}

void VolumeSmoke::setBlockers(const std::vector<VoxBox>& boxes) {
    auto touch = [&](const VoxBox& b) {
        notifyCarved(Vec3((float)b.x0, (float)b.y0, (float)b.z0) * voxelSize_, Vec3((float)b.x1, (float)b.y1, (float)b.z1) * voxelSize_);
    };
    for (const VoxBox& b : blockers_)
        if (std::find(boxes.begin(), boxes.end(), b) == boxes.end()) touch(b);
    for (const VoxBox& b : boxes)
        if (std::find(blockers_.begin(), blockers_.end(), b) == blockers_.end()) touch(b);
    blockers_ = boxes;
}

void VolumeSmoke::notifyCarved(const Vec3& mn, const Vec3& mx) {
    for (Domain* d : domains_) {
        const int i0 = (int)std::floor((mn.x - d->origin.x) / d->h) - 1, i1 = (int)std::floor((mx.x - d->origin.x) / d->h) + 1;
        const int j0 = (int)std::floor((mn.y - d->origin.y) / d->h) - 1, j1 = (int)std::floor((mx.y - d->origin.y) / d->h) + 1;
        const int k0 = (int)std::floor((mn.z - d->origin.z) / d->h) - 1, k1 = (int)std::floor((mx.z - d->origin.z) / d->h) + 1;
        if (i1 < 0 || j1 < 0 || k1 < 0 || i0 >= d->nx || j0 >= d->ny || k0 >= d->nz) continue;
        for (int bk = std::max(0, k0) / kB; bk <= std::min(d->nz - 1, k1) / kB; ++bk)
            for (int bj = std::max(0, j0) / kB; bj <= std::min(d->ny - 1, j1) / kB; ++bj)
                for (int bi = std::max(0, i0) / kB; bi <= std::min(d->nx - 1, i1) / kB; ++bi) {
                    d->maskOk[(size_t)d->bIdx(bi, bj, bk)] = 0;
                    d->act[(size_t)d->bIdx(bi, bj, bk)] = 1;   // (the smoke next to the new opening must start to move)
                }
    }
}

// ------------------------------------------------------------------------------------------------- emission

void VolumeSmoke::emit(SmokeKind kind, const Vec3& pos, float amount, float radiusM, const Vec3& velocity, float heat) {
    if (amount <= 0.0f || !enabled_) return;
    syncEdits();   // (a wall that has just been blown open must be open before the smoke is put into the room)
    Domain* d0 = domainFor(pos, true);
    Domain& dm = *d0;
    Domain* d = d0;
    const KindSpec& ks = kKinds[(int)kind];
    const float h = d->h;
    // a point that is outside the window (it was handed to the nearest one) is moved inside it
    const Vec3 lo = d->origin + Vec3(3 * h, 1.5f * h, 3 * h), hi = d->origin + Vec3(d->nx * h - 3 * h, d->ny * h - 3 * h, d->nz * h - 3 * h);
    const Vec3 pos2(std::clamp(pos.x, lo.x, hi.x), std::clamp(pos.y, lo.y, hi.y), std::clamp(pos.z, lo.z, hi.z));
    (void)dm;
    const float r = std::clamp(radiusM, 0.6f * h, 0.3f * std::min(d->nx, d->nz) * h);
    const int i0 = (int)std::floor((pos2.x - r - d->origin.x) / h), i1 = (int)std::floor((pos2.x + r - d->origin.x) / h);
    const int j0 = (int)std::floor((pos2.y - r - d->origin.y) / h), j1 = (int)std::floor((pos2.y + r - d->origin.y) / h);
    const int k0 = (int)std::floor((pos2.z - r - d->origin.z) / h), k1 = (int)std::floor((pos2.z + r - d->origin.z) / h);
    // make sure the masks are known there, then spread the smoke over the open cells of the sphere
    for (int k = std::max(0, k0); k <= std::min(d->nz - 1, k1); ++k)
        for (int j = std::max(0, j0); j <= std::min(d->ny - 1, j1); ++j)
            for (int i = std::max(0, i0); i <= std::min(d->nx - 1, i1); ++i) {
                const int b = d->bIdx(i / kB, j / kB, k / kB);
                if (!d->maskOk[(size_t)b]) refreshMask(*d, b);
            }
    struct Cell { size_t c; int i, j, k; float wgt; };
    std::vector<Cell> cells;
    double wsum = 0.0;
    for (int k = std::max(0, k0); k <= std::min(d->nz - 1, k1); ++k)
        for (int j = std::max(0, j0); j <= std::min(d->ny - 1, j1); ++j)
            for (int i = std::max(0, i0); i <= std::min(d->nx - 1, i1); ++i) {
                const size_t c = d->ci(i, j, k);
                if (d->mask[c] & 1) continue;
                const float dx = d->origin.x + (i + 0.5f) * h - pos2.x, dy = d->origin.y + (j + 0.5f) * h - pos2.y, dz = d->origin.z + (k + 0.5f) * h - pos2.z;
                const float rr = (dx * dx + dy * dy + dz * dz) / (r * r);
                if (rr > 1.0f) continue;
                const float wgt = 1.0f - rr;
                cells.push_back({c, i, j, k, wgt});
                wsum += wgt;
            }
    if (cells.empty()) {
        // a small emission whose sphere holds no cell centre (it happens at LOW, 1 m cells, for anything under about a cubic
        // metre - a pane of glass): it goes into the open cell it is in, or the nearest open neighbour, instead of vanishing
        const int ci = (int)std::floor((pos2.x - d->origin.x) / h), cj = (int)std::floor((pos2.y - d->origin.y) / h), ck = (int)std::floor((pos2.z - d->origin.z) / h);
        float bestD = 1e30f;
        for (int dk = -1; dk <= 1; ++dk) for (int dj = -1; dj <= 1; ++dj) for (int di = -1; di <= 1; ++di) {
            const int i = ci + di, j = cj + dj, k = ck + dk;
            if (!d->inside(i, j, k)) continue;
            const int b = d->bIdx(i / kB, j / kB, k / kB);
            if (!d->maskOk[(size_t)b]) refreshMask(*d, b);
            const size_t c = d->ci(i, j, k);
            if (d->mask[c] & 1) continue;
            const float dx = d->origin.x + (i + 0.5f) * h - pos2.x, dy = d->origin.y + (j + 0.5f) * h - pos2.y, dz = d->origin.z + (k + 0.5f) * h - pos2.z;
            const float dd = dx * dx + dy * dy + dz * dz;
            if (dd < bestD) { bestD = dd; cells.assign(1, Cell{c, i, j, k, 1.0f}); }
        }
        wsum = cells.empty() ? 0.0 : 1.0;
    }
    if (cells.empty() || wsum <= 0.0) { stats_.emitDropped += amount; return; }   // inside solid matter: nowhere to go (counted)
    const float cellVol = h * h * h;
    const float hot = heat >= 0.0f ? heat : ks.heat;
    for (const Cell& c : cells) {
        const float dens = amount * (float)(c.wgt / wsum) / cellVol;   // density units so that sum(dens) * cellVol == amount
        float* ch = ks.channel == 0 ? &d->gas[c.c] : ks.channel == 1 ? &d->coarse[c.c] : &d->fine[c.c];
        const float old = ks.channel == 0 ? d->gas[c.c] : ks.channel == 1 ? d->coarse[c.c] : d->fine[c.c];
        if (ks.channel == 0) d->soot[c.c] = (d->soot[c.c] * old + ks.soot * dens) / std::max(1e-6f, old + dens);
        if (ks.channel == 1) d->brick[c.c] += ks.tint * dens;   // the brick part of the coarse dust travels as its own (sub-)density
        *ch += dens;
        d->temp[c.c] = std::max(d->temp[c.c], hot * std::min(1.0f, 0.3f + dens));
        d->act[(size_t)d->bIdx(c.i / kB, c.j / kB, c.k / kB)] = 1;
        // the emission's own air velocity (and an outward push from the centre for a blast)
        const float push = ks.expand * 6.0f * c.wgt;
        const float dx = d->origin.x + (c.i + 0.5f) * h - pos2.x, dy = d->origin.y + (c.j + 0.5f) * h - pos2.y, dz = d->origin.z + (c.k + 0.5f) * h - pos2.z;
        const float dl = std::max(1e-3f, std::sqrt(dx * dx + dy * dy + dz * dz));
        // hot gas expands: the volume it gains must go somewhere (out of every opening of a burning room)
        d->src[c.c] += 0.5f * hot * dens * cellVol / qp_.stepSeconds / cellVol;
        d->u[d->ui(c.i, c.j, c.k)] += velocity.x * c.wgt + push * dx / dl;
        d->v[d->vi(c.i, c.j, c.k)] += velocity.y * c.wgt + push * dy / dl;
        d->w[d->wi(c.i, c.j, c.k)] += velocity.z * c.wgt + push * dz / dl;
    }
    stats_.massIn += amount;
    d->idle = 0.0f;
    d->sourceActive = true;
    ++d->version;
}

void VolumeSmoke::emitBlast(const Vec3& pos, float energyMJ, float radiusM) {
    if (!enabled_) return;
    // a blast of E megajoules: the gas it makes (a few cubic metres of dense smoke per MJ, bounded), pushed out of the fireball
    const float amount = std::clamp(1.2f * std::pow(std::max(0.01f, energyMJ), 0.75f), 0.15f, 400.0f);   // sets the gas expansion below
    const float r = std::max(radiusM, 0.8f);
    // The smoke that is seen: a cloud about 1.4 blast radii across that starts at roughly the density where dust reads as opaque
    // (0.2 over a few metres). Measured against the first version, which made 15-25 times less and was invisible at 3 m and 9 m.
    const float cloud = 4.18879f * std::pow(1.4f * r, 3.0f);
    const float vis = std::clamp(0.18f * cloud, 0.15f, 2500.0f);
    emit(SmokeKind::Explosion, pos, vis, r, Vec3());
    emit(SmokeKind::ConcreteDust, pos + Vec3(0, 0.3f * r, 0), 0.8f * vis, 1.5f * r, Vec3(), 0.0f);
    emit(SmokeKind::FireSmoke, pos + Vec3(0, 0.2f * r, 0), 0.35f * vis, 0.9f * r, Vec3(), 1.4f);
    if (Domain* d = domainFor(pos, false)) {
        // divergence source: the expanding gas displaces the air around the fireball (it must flow out of every opening)
        const float h = d->h, rr = std::max(r * 1.4f, 1.5f * h);
        const int i0 = (int)std::floor((pos.x - rr - d->origin.x) / h), i1 = (int)std::floor((pos.x + rr - d->origin.x) / h);
        const int j0 = (int)std::floor((pos.y - rr - d->origin.y) / h), j1 = (int)std::floor((pos.y + rr - d->origin.y) / h);
        const int k0 = (int)std::floor((pos.z - rr - d->origin.z) / h), k1 = (int)std::floor((pos.z + rr - d->origin.z) / h);
        int cnt = 0;
        for (int k = std::max(0, k0); k <= std::min(d->nz - 1, k1); ++k)
            for (int j = std::max(0, j0); j <= std::min(d->ny - 1, j1); ++j)
                for (int i = std::max(0, i0); i <= std::min(d->nx - 1, i1); ++i)
                    if (!(d->mask[d->ci(i, j, k)] & 1)) ++cnt;
        if (cnt > 0) {
            // the hot gas takes up several times the volume of the smoke it makes: that volume is pushed out of the fireball in one step
            const float cvv = h * h * h;
            const float perCell = std::min(120.0f, 8.0f * amount / ((float)cnt * cvv * qp_.stepSeconds));
            for (int k = std::max(0, k0); k <= std::min(d->nz - 1, k1); ++k)
                for (int j = std::max(0, j0); j <= std::min(d->ny - 1, j1); ++j)
                    for (int i = std::max(0, i0); i <= std::min(d->nx - 1, i1); ++i)
                        if (!(d->mask[d->ci(i, j, k)] & 1)) d->src[d->ci(i, j, k)] += perCell;
        }
    }
}

// ----------------------------------------------------------------------------------------------- probes

static float trilerp(const std::vector<float>& f, int nx, int ny, int nz, float gx, float gy, float gz) {
    gx = std::clamp(gx, 0.0f, (float)nx - 1.001f); gy = std::clamp(gy, 0.0f, (float)ny - 1.001f); gz = std::clamp(gz, 0.0f, (float)nz - 1.001f);
    int i = (int)gx, j = (int)gy, k = (int)gz;
    float fx = gx - i, fy = gy - j, fz = gz - k;
    auto at = [&](int a, int b, int c) { return f[((size_t)c * ny + b) * nx + a]; };
    float c00 = at(i, j, k) + (at(i + 1, j, k) - at(i, j, k)) * fx, c10 = at(i, j + 1, k) + (at(i + 1, j + 1, k) - at(i, j + 1, k)) * fx;
    float c01 = at(i, j, k + 1) + (at(i + 1, j, k + 1) - at(i, j, k + 1)) * fx, c11 = at(i, j + 1, k + 1) + (at(i + 1, j + 1, k + 1) - at(i, j + 1, k + 1)) * fx;
    float a = c00 + (c10 - c00) * fy, b = c01 + (c11 - c01) * fy;
    return a + (b - a) * fz;
}

float VolumeSmoke::channelAt(const Vec3& p, int channel) const {
    for (const Domain* d : domains_) {
        const float gx = (p.x - d->origin.x) / d->h - 0.5f, gy = (p.y - d->origin.y) / d->h - 0.5f, gz = (p.z - d->origin.z) / d->h - 0.5f;
        if (gx < -0.5f || gy < -0.5f || gz < -0.5f || gx > d->nx - 0.5f || gy > d->ny - 0.5f || gz > d->nz - 0.5f) continue;
        const std::vector<float>& f = channel == 0 ? d->gas : channel == 1 ? d->coarse : channel == 3 ? d->brick : d->fine;
        return trilerp(f, d->nx, d->ny, d->nz, gx, gy, gz);
    }
    return 0.0f;
}
float VolumeSmoke::densityAt(const Vec3& p) const { return channelAt(p, 0) + channelAt(p, 1) + channelAt(p, 2); }
float VolumeSmoke::tempAt(const Vec3& p) const {
    for (const Domain* d : domains_) {
        const float gx = (p.x - d->origin.x) / d->h - 0.5f, gy = (p.y - d->origin.y) / d->h - 0.5f, gz = (p.z - d->origin.z) / d->h - 0.5f;
        if (gx < -0.5f || gy < -0.5f || gz < -0.5f || gx > d->nx - 0.5f || gy > d->ny - 0.5f || gz > d->nz - 0.5f) continue;
        return trilerp(d->temp, d->nx, d->ny, d->nz, gx, gy, gz);
    }
    return 0.0f;
}
Vec3 VolumeSmoke::velocityAt(const Vec3& p) const {
    for (const Domain* d : domains_) {
        const float gx = (p.x - d->origin.x) / d->h, gy = (p.y - d->origin.y) / d->h, gz = (p.z - d->origin.z) / d->h;
        if (gx < 0 || gy < 0 || gz < 0 || gx > d->nx || gy > d->ny || gz > d->nz) continue;
        return Vec3(trilerp(d->u, d->nx + 1, d->ny, d->nz, gx, gy - 0.5f, gz - 0.5f), trilerp(d->v, d->nx, d->ny + 1, d->nz, gx - 0.5f, gy, gz - 0.5f),
                    trilerp(d->w, d->nx, d->ny, d->nz + 1, gx - 0.5f, gy - 0.5f, gz));
    }
    return Vec3();
}
double VolumeSmoke::massIn(const Vec3& mn, const Vec3& mx) const {
    double m = 0;
    for (const Domain* d : domains_) {
        const int i0 = std::max(0, (int)std::floor((mn.x - d->origin.x) / d->h)), i1 = std::min(d->nx - 1, (int)std::floor((mx.x - d->origin.x) / d->h));
        const int j0 = std::max(0, (int)std::floor((mn.y - d->origin.y) / d->h)), j1 = std::min(d->ny - 1, (int)std::floor((mx.y - d->origin.y) / d->h));
        const int k0 = std::max(0, (int)std::floor((mn.z - d->origin.z) / d->h)), k1 = std::min(d->nz - 1, (int)std::floor((mx.z - d->origin.z) / d->h));
        const double cv = (double)d->h * d->h * d->h;
        for (int k = k0; k <= k1; ++k) for (int j = j0; j <= j1; ++j) for (int i = i0; i <= i1; ++i) {
            const size_t c = d->ci(i, j, k);
            m += ((double)d->gas[c] + d->coarse[c] + d->fine[c]) * cv;
        }
    }
    return m;
}

// -------------------------------------------------------------------------------------------------- step

void VolumeSmoke::step(float dt, const Vec3& wind) {
    accum_ += dt;
    const float sdt = qp_.stepSeconds * rateScale_;
    int guard = 0;
    while (accum_ >= sdt && guard++ < 4) {
        accum_ -= sdt;
        const double t0 = nowMs();
        for (Domain* d : domains_) stepDomain(*d, sdt, wind);
        time_ += sdt;
        // release domains that have been empty for a while
        for (size_t i = 0; i < domains_.size();) {
            Domain* d = domains_[i];
            int act = 0; for (uint8_t a : d->act) act += a;
            if (act == 0 && d->idle > 3.0f) { delete d; domains_.erase(domains_.begin() + (long)i); } else ++i;
        }
        const float ms = (float)(nowMs() - t0);
        stats_.lastStepMs = ms;
        {   int ab = 0; for (const Domain* dd : domains_) for (uint8_t a : dd->act) ab += a;
            stats_.cellsAfterStep = ab * kB * kB * kB; }
        stats_.maxStepMs = std::max(stats_.maxStepMs, ms);
        // Automatic degrade, in this order: a step that runs over its budget first lowers the update rate (the smoke moves in bigger,
        // less frequent steps: nothing is lost, it just updates less often), then shrinks the active-cell cap down to 60% (thin smoke at
        // the edges is dropped first). A run of cheap steps gives both back, the cap first.
        const float budget = quality_ == SmokeQuality::Low ? 8.0f : quality_ == SmokeQuality::Medium ? 12.0f : 18.0f;
        if (!autoDegrade_) {}
        else if (ms > budget) {
            if (rateScale_ < 2.4f) rateScale_ = std::min(2.5f, rateScale_ * 1.25f);
            else capScale_ = std::max(0.6f, capScale_ * 0.92f);
        } else if (ms < 0.5f * budget) {
            if (capScale_ < 1.0f) capScale_ = std::min(1.0f, capScale_ * 1.03f);
            else if (rateScale_ > 1.0f) rateScale_ = std::max(1.0f, rateScale_ * 0.97f);
        }
        ++stats_.steps;
    }
    if (guard >= 4) accum_ = 0.0f;   // never spiral: drop the backlog
    // statistics
    stats_.domains = (int)domains_.size();
    stats_.activeBricks = 0; stats_.activeCells = 0; stats_.totalCells = 0; stats_.memoryBytes = 0; stats_.massNow = 0;
    for (const Domain* d : domains_) {
        for (uint8_t a : d->act) stats_.activeBricks += a;
        stats_.totalCells += (int)d->cells();
        stats_.memoryBytes += d->bytes();
        const double cv = (double)d->h * d->h * d->h;
        for (size_t c = 0; c < d->cells(); ++c) stats_.massNow += ((double)d->gas[c] + d->coarse[c] + d->fine[c]) * cv;
    }
    stats_.activeCells = stats_.activeBricks * kB * kB * kB;
    stats_.capScale = capScale_;
    stats_.rateScale = rateScale_;
}

void VolumeSmoke::stepDomain(Domain& d, float dt, const Vec3& wind) {
    const int nx = d.nx, ny = d.ny, nz = d.nz;
    const float h = d.h, ih = 1.0f / h;
    const int nb = d.bx * d.by * d.bz;
    d.idle += dt;
    // masks of the active bricks and their neighbours
    std::vector<uint8_t> use((size_t)nb, 0);
    for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi)
        if (d.act[(size_t)d.bIdx(bi, bj, bk)])
            for (int dk = -1; dk <= 1; ++dk) for (int dj = -1; dj <= 1; ++dj) for (int di = -1; di <= 1; ++di) {
                int a = bi + di, b = bj + dj, c = bk + dk;
                if (a < 0 || b < 0 || c < 0 || a >= d.bx || b >= d.by || c >= d.bz) continue;
                use[(size_t)d.bIdx(a, b, c)] = 1;
            }
    for (int b = 0; b < nb; ++b) if (use[(size_t)b] && !d.maskOk[(size_t)b]) refreshMask(d, b);
    // (a brick that carried smoke last step and is active now keeps its halo: advection reaches at most one brick per step)
    auto forBricks = [&](auto&& fn) {
        for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
            if (!use[(size_t)d.bIdx(bi, bj, bk)]) continue;
            const int i0 = bi * kB, j0 = bj * kB, k0 = bk * kB;
            fn(i0, std::min(nx, i0 + kB), j0, std::min(ny, j0 + kB), k0, std::min(nz, k0 + kB));
        }
    };
    auto solidC = [&](int i, int j, int k) { return !d.inside(i, j, k) ? false : (d.mask[d.ci(i, j, k)] & 1) != 0; };
    // is the face blocked? the flags of every cell in the working set are computed once per step
    auto computeFb = [&](int i, int j, int k) {
        const uint8_t m = d.mask[d.ci(i, j, k)];
        const uint8_t xm = i > 0 ? d.mask[d.ci(i - 1, j, k)] : 0, ym = j > 0 ? d.mask[d.ci(i, j - 1, k)] : 0, zm = k > 0 ? d.mask[d.ci(i, j, k - 1)] : 0;
        uint8_t f = 0;
        if (((m | xm) & (1 | 2)) != 0) f |= 1;
        if (((m | ym) & (1 | 4)) != 0) f |= 2;
        if (((m | zm) & (1 | 8)) != 0) f |= 4;
        if (i + 1 == nx && (m & (1 | 2))) f |= 8;
        if (j + 1 == ny && (m & (1 | 4))) f |= 16;
        if (k + 1 == nz && (m & (1 | 8))) f |= 32;
        d.fb[d.ci(i, j, k)] = f;
    };
    for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
        if (!use[(size_t)d.bIdx(bi, bj, bk)]) continue;
        for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB); ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB); ++j) for (int i = bi * kB; i < std::min(nx, (bi + 1) * kB); ++i) computeFb(i, j, k);
    }
    auto blockedU = [&](int i, int j, int k) { return i < nx ? (d.fb[d.ci(i, j, k)] & 1) != 0 : (d.fb[d.ci(nx - 1, j, k)] & 8) != 0; };
    auto blockedV = [&](int i, int j, int k) { return j < ny ? (d.fb[d.ci(i, j, k)] & 2) != 0 : (d.fb[d.ci(i, ny - 1, k)] & 16) != 0; };
    auto blockedW = [&](int i, int j, int k) { return k < nz ? (d.fb[d.ci(i, j, k)] & 4) != 0 : (d.fb[d.ci(i, j, nz - 1)] & 32) != 0; };
    (void)solidC;

    double tp0 = nowMs(), tpPrev = tp0; auto lap = [&](int idx) { const double t = nowMs(); stats_.phaseMs[idx] = stats_.phaseMs[idx] * 0.95f + (float)(t - tpPrev) * 0.05f; tpPrev = t; };
    // ---- forces: buoyancy / settling, turbulence, wind
    const float kT = 8.0f;                  // m/s^2 per unit temperature (Boussinesq)
    const float turb = quality_ == SmokeQuality::Low ? 0.6f : 1.4f;
    const float tt = time_;
    forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
        for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
            const size_t c = d.ci(i, j, k);
            if (d.mask[c] & 1) continue;
            const float dens = d.gas[c] + d.coarse[c] + d.fine[c];
            const float tp = d.temp[c];
            if (dens < 1e-5f && tp < 1e-3f) continue;
            // buoyancy of the hot gas, weight of the dust (acts on the cell's two vertical faces by half each)
            float ay = kT * tp * std::min(1.0f, d.gas[c] * 4.0f + 0.2f) - 1.2f * (d.coarse[c] + 0.3f * d.fine[c]) / (1.0f + dens);
            const float fy = 0.5f * dt * ay;
            if (j > 0 && !blockedV(i, j, k)) d.v[d.vi(i, j, k)] += fy;
            if (j + 1 < ny && !blockedV(i, j + 1, k)) d.v[d.vi(i, j + 1, k)] += fy;
            if (j + 1 == ny) d.v[d.vi(i, ny, k)] += fy;
            // turbulence where there is smoke (swirl decorrelated by position and time)
            const float amp = turb * dt * std::min(1.0f, dens * 2.0f) * (0.3f + std::min(1.0f, tp));
            const float px = (d.origin.x + i * h) * 0.31f, py = (d.origin.y + j * h) * 0.31f + tt * 0.6f, pz = (d.origin.z + k * h) * 0.31f;
            if (!blockedU(i, j, k)) d.u[d.ui(i, j, k)] += amp * vnoise(px, py, pz);
            if (!blockedV(i, j, k)) d.v[d.vi(i, j, k)] += amp * 0.7f * vnoise(px + 17.3f, py + 5.1f, pz - 3.7f);
            if (!blockedW(i, j, k)) d.w[d.wi(i, j, k)] += amp * vnoise(px - 9.9f, py + 2.2f, pz + 11.1f);
            // wind on smoke that has open sky above it
            if ((wind.x != 0.0f || wind.z != 0.0f) && (j + 2 >= ny || !(d.mask[d.ci(i, std::min(ny - 1, j + 2), k)] & 1))) {
                d.u[d.ui(i, j, k)] += (wind.x - d.u[d.ui(i, j, k)]) * 0.3f * dt;
                d.w[d.wi(i, j, k)] += (wind.z - d.w[d.wi(i, j, k)]) * 0.3f * dt;
            }
        }
    });

    lap(0);
    // ---- vorticity confinement (keeps the small eddies of a plume alive)
    if (qp_.vorticity) {
        std::vector<float>& om = d.t0;   // |omega| (cell)
        std::fill(om.begin(), om.end(), 0.0f);
        auto vel = [&](int i, int j, int k, float& a, float& b, float& c2) {
            a = 0.5f * (d.u[d.ui(i, j, k)] + d.u[d.ui(i + 1, j, k)]);
            b = 0.5f * (d.v[d.vi(i, j, k)] + d.v[d.vi(i, j + 1, k)]);
            c2 = 0.5f * (d.w[d.wi(i, j, k)] + d.w[d.wi(i, j, k + 1)]);
        };
        std::vector<Vec3>& wv = d.wv;
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = std::max(1, k0); k < std::min(nz - 1, k1); ++k) for (int j = std::max(1, j0); j < std::min(ny - 1, j1); ++j) for (int i = std::max(1, i0); i < std::min(nx - 1, i1); ++i) {
                if (d.gas[d.ci(i, j, k)] + d.coarse[d.ci(i, j, k)] + d.fine[d.ci(i, j, k)] < 0.01f) continue;
                float a0, b0, c0, a1, b1, c1;
                vel(i, j + 1, k, a1, b1, c1); vel(i, j - 1, k, a0, b0, c0); const float duy = a1 - a0, dwy = c1 - c0;
                vel(i, j, k + 1, a1, b1, c1); vel(i, j, k - 1, a0, b0, c0); const float duz = a1 - a0, dvz = b1 - b0;
                vel(i + 1, j, k, a1, b1, c1); vel(i - 1, j, k, a0, b0, c0); const float dvx = b1 - b0, dwx = c1 - c0;
                const Vec3 w3((dwy - dvz) * 0.5f * ih, (duz - dwx) * 0.5f * ih, (dvx - duy) * 0.5f * ih);
                wv[d.ci(i, j, k)] = w3;
                om[d.ci(i, j, k)] = length(w3);
            }
        });
        const float eps = 0.45f * h;
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = std::max(2, k0); k < std::min(nz - 2, k1); ++k) for (int j = std::max(2, j0); j < std::min(ny - 2, j1); ++j) for (int i = std::max(2, i0); i < std::min(nx - 2, i1); ++i) {
                const size_t c = d.ci(i, j, k);
                if (om[c] < 1e-3f) continue;
                Vec3 g((om[d.ci(i + 1, j, k)] - om[d.ci(i - 1, j, k)]) * 0.5f * ih, (om[d.ci(i, j + 1, k)] - om[d.ci(i, j - 1, k)]) * 0.5f * ih, (om[d.ci(i, j, k + 1)] - om[d.ci(i, j, k - 1)]) * 0.5f * ih);
                const float gl = length(g);
                if (gl < 1e-5f) continue;
                const Vec3 N = g / gl;
                const Vec3 f = cross(N, wv[c]) * (eps * dt);
                if (!blockedU(i, j, k)) d.u[d.ui(i, j, k)] += f.x * 0.5f;
                if (!blockedU(i + 1, j, k)) d.u[d.ui(i + 1, j, k)] += f.x * 0.5f;
                if (!blockedV(i, j, k)) d.v[d.vi(i, j, k)] += f.y * 0.5f;
                if (!blockedV(i, j + 1, k)) d.v[d.vi(i, j + 1, k)] += f.y * 0.5f;
                if (!blockedW(i, j, k)) d.w[d.wi(i, j, k)] += f.z * 0.5f;
                if (!blockedW(i, j, k + 1)) d.w[d.wi(i, j, k + 1)] += f.z * 0.5f;
            }
        });
    }

    lap(1);
    // ---- boundary: no flow through solid faces
    auto enforce = [&]() {
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                if (blockedU(i, j, k)) d.u[d.ui(i, j, k)] = 0.0f;
                if (blockedV(i, j, k)) d.v[d.vi(i, j, k)] = 0.0f;
                if (blockedW(i, j, k)) d.w[d.wi(i, j, k)] = 0.0f;
                if (i + 1 == nx && blockedU(nx, j, k)) d.u[d.ui(nx, j, k)] = 0.0f;
                if (j + 1 == ny && blockedV(i, ny, k)) d.v[d.vi(i, ny, k)] = 0.0f;
                if (k + 1 == nz && blockedW(i, j, nz)) d.w[d.wi(i, j, nz)] = 0.0f;
            }
        });
    };
    enforce();

    // ---- advection (semi-Lagrangian) of the velocity. It comes BEFORE the projection (Stam's order): the field that then carries the smoke
    //      has been made divergence-free, which is what lets a closed room hold its smoke and a hole in a wall vent it.
    auto sampleU = [&](float x, float y, float z) { return trilerp(d.u, nx + 1, ny, nz, x * ih, y * ih - 0.5f, z * ih - 0.5f); };
    auto sampleV = [&](float x, float y, float z) { return trilerp(d.v, nx, ny + 1, nz, x * ih - 0.5f, y * ih, z * ih - 0.5f); };
    auto sampleW = [&](float x, float y, float z) { return trilerp(d.w, nx, ny, nz + 1, x * ih - 0.5f, y * ih - 0.5f, z * ih); };
    auto velAt = [&](float x, float y, float z) { return Vec3(sampleU(x, y, z), sampleV(x, y, z), sampleW(x, y, z)); };
    forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
        for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
            // the lower faces of the cell (and the far faces at the domain edge)
            auto adv = [&](float px, float py, float pz, int comp) {
                const Vec3 v0 = velAt(px, py, pz);
                const float bx = px - dt * v0.x, by = py - dt * v0.y, bz = pz - dt * v0.z;
                return comp == 0 ? sampleU(bx, by, bz) : comp == 1 ? sampleV(bx, by, bz) : sampleW(bx, by, bz);
            };
            if (!blockedU(i, j, k)) d.u2[d.ui(i, j, k)] = adv(i * h, (j + 0.5f) * h, (k + 0.5f) * h, 0); else d.u2[d.ui(i, j, k)] = 0.0f;
            if (!blockedV(i, j, k)) d.v2[d.vi(i, j, k)] = adv((i + 0.5f) * h, j * h, (k + 0.5f) * h, 1); else d.v2[d.vi(i, j, k)] = 0.0f;
            if (!blockedW(i, j, k)) d.w2[d.wi(i, j, k)] = adv((i + 0.5f) * h, (j + 0.5f) * h, k * h, 2); else d.w2[d.wi(i, j, k)] = 0.0f;
            if (i + 1 == nx) d.u2[d.ui(nx, j, k)] = blockedU(nx, j, k) ? 0.0f : adv(nx * h, (j + 0.5f) * h, (k + 0.5f) * h, 0);
            if (j + 1 == ny) d.v2[d.vi(i, ny, k)] = blockedV(i, ny, k) ? 0.0f : adv((i + 0.5f) * h, ny * h, (k + 0.5f) * h, 1);
            if (k + 1 == nz) d.w2[d.wi(i, j, nz)] = blockedW(i, j, nz) ? 0.0f : adv((i + 0.5f) * h, (j + 0.5f) * h, nz * h, 2);
        }
    });
    d.u.swap(d.u2); d.v.swap(d.v2); d.w.swap(d.w2);

    lap(3);

    // ---- pressure projection (Jacobi): the air is incompressible; solid faces are walls, the domain edge is open (p = 0 outside)
    {
        const float h2 = h * h;
        std::vector<float>& D = d.t1;   // divergence minus source
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                const size_t c = d.ci(i, j, k);
                if (d.mask[c] & 1) { D[c] = 0.0f; d.q[c] = 0.0f; continue; }
                D[c] = ((d.u[d.ui(i + 1, j, k)] - d.u[d.ui(i, j, k)]) + (d.v[d.vi(i, j + 1, k)] - d.v[d.vi(i, j, k)]) + (d.w[d.wi(i, j, k + 1)] - d.w[d.wi(i, j, k)])) * ih - d.src[c];
            }
        });
        // red-black Gauss-Seidel, in place, warm-started from the previous step's pressure (twice as fast as Jacobi per sweep)
        for (int it = 0; it < qp_.pressureIters; ++it) {
            for (int color = 0; color < 2; ++color) {
                forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
                    for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0 + (((i0 + j + k) & 1) != color); i < i1; i += 2) {
                        const size_t c = d.ci(i, j, k);
                        if (d.mask[c] & 1) continue;
                        float sum = 0.0f; int open = 0;
                        // an open face contributes the neighbour's pressure (0 beyond the domain edge)
                        if (!blockedU(i, j, k))     { ++open; if (i > 0) sum += d.q[c - 1]; }
                        if (!blockedU(i + 1, j, k)) { ++open; if (i + 1 < nx) sum += d.q[c + 1]; }
                        if (!blockedV(i, j, k))     { ++open; if (j > 0) sum += d.q[c - nx]; }
                        if (!blockedV(i, j + 1, k)) { ++open; if (j + 1 < ny) sum += d.q[c + nx]; }
                        if (!blockedW(i, j, k))     { ++open; if (k > 0) sum += d.q[c - (size_t)nx * ny]; }
                        if (!blockedW(i, j, k + 1)) { ++open; if (k + 1 < nz) sum += d.q[c + (size_t)nx * ny]; }
                        d.q[c] = open ? (sum - h2 * D[c]) / (float)open : 0.0f;
                    }
                });
            }
        }
        // subtract the pressure gradient on every open face (and the faces at the domain edge: pressure outside is 0)
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                const size_t c = d.ci(i, j, k);
                if (!blockedU(i, j, k))  { float qa = i > 0 ? d.q[c - 1] : 0.0f;       d.u[d.ui(i, j, k)] -= (d.q[c] - qa) * ih; }
                if (!blockedV(i, j, k))  { float qa = j > 0 ? d.q[c - nx] : 0.0f;      d.v[d.vi(i, j, k)] -= (d.q[c] - qa) * ih; }
                if (!blockedW(i, j, k))  { float qa = k > 0 ? d.q[c - (size_t)nx * ny] : 0.0f; d.w[d.wi(i, j, k)] -= (d.q[c] - qa) * ih; }
                if (i + 1 == nx && !blockedU(nx, j, k)) d.u[d.ui(nx, j, k)] -= (0.0f - d.q[c]) * ih;
                if (j + 1 == ny && !blockedV(i, ny, k)) d.v[d.vi(i, ny, k)] -= (0.0f - d.q[c]) * ih;
                if (k + 1 == nz && !blockedW(i, j, nz)) d.w[d.wi(i, j, nz)] -= (0.0f - d.q[c]) * ih;
            }
        });
        enforce();
        // the divergence sources act for one step only
        std::fill(d.src.begin(), d.src.end(), 0.0f);
    }

    lap(2);
    // Smoke densities are advected with a conservative finite-volume scheme (van Leer limited fluxes through the staggered
    // faces): what leaves one cell enters its neighbour, a blocked face carries nothing, so a closed room keeps its smoke and
    // the mass that leaves through the domain edge is counted exactly. Soot and temperature are only weights/heat and use the
    // plain semi-Lagrangian lookup.
    std::vector<float>& nsoot = d.nsoot;
    std::vector<float>& ntemp = d.ntemp;
    auto sampleS = [&](const std::vector<float>& f, float x, float y, float z) {
        // solid-aware trilinear: solid cells do not contribute (their weight is dropped)
        float gx = x * ih - 0.5f, gy = y * ih - 0.5f, gz = z * ih - 0.5f;
        if (gx < -1.0f || gy < -1.0f || gz < -1.0f || gx > nx || gy > ny || gz > nz) return 0.0f;   // beyond the domain: clean air
        int i = (int)std::floor(gx), j = (int)std::floor(gy), k = (int)std::floor(gz);
        float fx = gx - i, fy = gy - j, fz = gz - k, acc = 0.0f, ws = 0.0f;
        for (int c = 0; c < 2; ++c) for (int b = 0; b < 2; ++b) for (int a = 0; a < 2; ++a) {
            int ii = i + a, jj = j + b, kk = k + c;
            float wgt = (a ? fx : 1 - fx) * (b ? fy : 1 - fy) * (c ? fz : 1 - fz);
            if (ii < 0 || jj < 0 || kk < 0 || ii >= nx || jj >= ny || kk >= nz) { ws += wgt; continue; }   // open air outside: zero
            if (d.mask[d.ci(ii, jj, kk)] & 1) continue;
            acc += wgt * f[d.ci(ii, jj, kk)]; ws += wgt;
        }
        return ws > 1e-4f ? acc / ws : 0.0f;
    };
    const float cool = std::exp(-0.45f * dt);
    const float dissGas = std::exp(-0.006f * dt), dissCoarse = std::exp(-0.004f * dt), dissFine = std::exp(-0.008f * dt);
    const float settleCoarse = 0.30f, settleFine = 0.06f;   // m/s
    double outAcc = 0.0, settledAcc = 0.0, dissAcc = 0.0, clampAcc = 0.0;
    const double cv = (double)h * h * h;
    forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
        for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
            const size_t c = d.ci(i, j, k);
            if (d.mask[c] & 1) continue;
            const float x = (i + 0.5f) * h, y = (j + 0.5f) * h, z = (k + 0.5f) * h;
            const Vec3 v0 = velAt(x, y, z);
            const float bx = x - dt * v0.x, by = y - dt * v0.y, bz = z - dt * v0.z;
            nsoot[c] = d.gas[c] > 1e-6f || d.coarse[c] > 1e-6f ? std::clamp(sampleS(d.soot, bx, by, bz), 0.0f, 1.0f) : 0.0f;
            ntemp[c] = sampleS(d.temp, bx, by, bz) * cool;
        }
    });
    {
        // sub-steps so that no face moves more than a third of a cell
        float vmax = 0.0f;
        forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
            for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                vmax = std::max(vmax, std::max(std::fabs(d.u[d.ui(i, j, k)]), std::max(std::fabs(d.v[d.vi(i, j, k)]), std::fabs(d.w[d.wi(i, j, k)]))));
            }
        });
        vmax += settleCoarse;
        const int nsub = std::clamp((int)std::ceil(vmax * dt / (0.3f * h)), 1, 5);
        const float dts = dt / (float)nsub, vcap = 0.3f * h / dts;
        auto flux = [&](const std::vector<float>& f, int axis, int i, int j, int k, float settle) -> float {
            float vel;
            const int di = axis == 0, dj = axis == 1, dk = axis == 2;
            if (axis == 0) { if (blockedU(i, j, k)) return 0.0f; vel = d.u[d.ui(i, j, k)]; }
            else if (axis == 1) { if (blockedV(i, j, k)) return 0.0f; vel = d.v[d.vi(i, j, k)] - settle; }
            else { if (blockedW(i, j, k)) return 0.0f; vel = d.w[d.wi(i, j, k)]; }
            vel = std::clamp(vel, -vcap, vcap);
            if (vel == 0.0f) return 0.0f;
            auto val = [&](int a, int b, int c, float fallback) {
                if (!d.inside(a, b, c) || (d.mask[d.ci(a, b, c)] & 1)) return fallback;
                return f[d.ci(a, b, c)];
            };
            auto vl = [](float d1, float d2) { return d1 * d2 > 0.0f ? 2.0f * d1 * d2 / (d1 + d2) : 0.0f; };
            const bool aIn = d.inside(i - di, j - dj, k - dk), bIn = d.inside(i, j, k);
            if (vel > 0.0f) {
                if (!aIn) return 0.0f;                                  // nothing comes in from outside the domain
                const float a = val(i - di, j - dj, k - dk, 0.0f);
                if (a <= 0.0f) return 0.0f;                             // nothing upwind: the limited flux is exactly zero
                const float b = val(i, j, k, a), aa = val(i - 2 * di, j - 2 * dj, k - 2 * dk, a);
                return vel * std::max(0.0f, a + 0.5f * vl(a - aa, b - a));
            }
            if (!bIn) return 0.0f;
            const float b = val(i, j, k, 0.0f);
            if (b <= 0.0f) return 0.0f;                                 // nothing upwind: the limited flux is exactly zero
            const float a = val(i - di, j - dj, k - dk, b), bb = val(i + di, j + dj, k + dk, b);
            return vel * std::max(0.0f, b - 0.5f * vl(b - a, bb - b));
        };
        std::vector<uint8_t> nzb((size_t)nb, 0), need((size_t)nb, 0);   // per channel: bricks holding some of it, and those plus their neighbours
        auto needAt = [&](int i, int j, int k) { return need[(size_t)d.bIdx(i / kB, j / kB, k / kB)] != 0; };
        auto forNeed = [&](auto&& fn) {
            for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
                if (!need[(size_t)d.bIdx(bi, bj, bk)]) continue;
                const int i0 = bi * kB, j0 = bj * kB, k0 = bk * kB;
                fn(i0, std::min(nx, i0 + kB), j0, std::min(ny, j0 + kB), k0, std::min(nz, k0 + kB));
            }
        };
        std::vector<float>& Fx = d.u2; std::vector<float>& Fy = d.v2; std::vector<float>& Fz = d.w2;   // (the face arrays are free again here)
        auto advect = [&](std::vector<float>& f, float settle, bool count) {
            // The limited flux through a face reaches two cells to each side and the smoke moves at most 1.5 cells in the sub-steps
            // together, so a brick whose own and 26 neighbouring bricks hold none of this channel has all-zero fluxes and keeps its
            // (zero) values: it is skipped, with exactly the same result as computing it.
            std::fill(nzb.begin(), nzb.end(), 0); std::fill(need.begin(), need.end(), 0);
            bool any = false;
            for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
                const size_t bid = (size_t)d.bIdx(bi, bj, bk);
                if (!use[bid]) continue;
                bool has = false;
                for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB) && !has; ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB) && !has; ++j) {
                    const float* row = &f[d.ci(bi * kB, j, k)];
                    const int n = std::min(nx, (bi + 1) * kB) - bi * kB;
                    for (int i = 0; i < n; ++i) if (row[i] > 0.0f) { has = true; break; }
                }
                if (has) { nzb[bid] = 1; any = true; }
            }
            if (!any) return;
            for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
                const size_t bid = (size_t)d.bIdx(bi, bj, bk);
                if (!nzb[bid]) continue;
                for (int dk = -1; dk <= 1; ++dk) for (int dj = -1; dj <= 1; ++dj) for (int di = -1; di <= 1; ++di) {
                    const int a = bi + di, b = bj + dj, c = bk + dk;
                    if (a < 0 || b < 0 || c < 0 || a >= d.bx || b >= d.by || c >= d.bz) continue;
                    const size_t nid = (size_t)d.bIdx(a, b, c);
                    if (use[nid]) need[nid] = 1;
                }
            }
            for (int s = 0; s < nsub; ++s) {
                // every face flux once (lower faces of the cells; the upper face where the next cell is outside the working set or the domain)
                forNeed([&](int i0, int i1, int j0, int j1, int k0, int k1) {
                    for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                        Fx[d.ui(i, j, k)] = flux(f, 0, i, j, k, 0.0f);
                        Fy[d.vi(i, j, k)] = flux(f, 1, i, j, k, settle);
                        Fz[d.wi(i, j, k)] = flux(f, 2, i, j, k, 0.0f);
                        if (i + 1 == nx || (i + 1 == i1 && !needAt(i + 1, j, k))) Fx[d.ui(i + 1, j, k)] = flux(f, 0, i + 1, j, k, 0.0f);
                        if (j + 1 == ny || (j + 1 == j1 && !needAt(i, j + 1, k))) Fy[d.vi(i, j + 1, k)] = flux(f, 1, i, j + 1, k, settle);
                        if (k + 1 == nz || (k + 1 == k1 && !needAt(i, j, k + 1))) Fz[d.wi(i, j, k + 1)] = flux(f, 2, i, j, k + 1, 0.0f);
                    }
                });
                forNeed([&](int i0, int i1, int j0, int j1, int k0, int k1) {
                    for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                        const size_t c = d.ci(i, j, k);
                        if (d.mask[c] & 1) continue;
                        const float fxl = Fx[d.ui(i, j, k)], fxu = Fx[d.ui(i + 1, j, k)];
                        const float fyl = Fy[d.vi(i, j, k)], fyu = Fy[d.vi(i, j + 1, k)];
                        const float fzl = Fz[d.wi(i, j, k)], fzu = Fz[d.wi(i, j, k + 1)];
                        if (count && (i == 0 || j == 0 || k == 0 || i + 1 == nx || j + 1 == ny || k + 1 == nz)) {
                            const double a = (double)dts * h * h;
                            if (i == 0 && fxl < 0) outAcc += -fxl * a;
                            if (i + 1 == nx && fxu > 0) outAcc += fxu * a;
                            if (j == 0 && fyl < 0) outAcc += -fyl * a;
                            if (j + 1 == ny && fyu > 0) outAcc += fyu * a;
                            if (k == 0 && fzl < 0) outAcc += -fzl * a;
                            if (k + 1 == nz && fzu > 0) outAcc += fzu * a;
                        }
                        const float raw = f[c] - dts * ih * ((fxu - fxl) + (fyu - fyl) + (fzu - fzl));
                        if (raw < 0.0f && count) clampAcc += -(double)raw * cv;   // (the limiter keeps this at round-off level; it is booked, not hidden)
                        d.t0[c] = std::max(0.0f, raw);
                    }
                });
                forNeed([&](int i0, int i1, int j0, int j1, int k0, int k1) {
                    for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
                        const size_t c = d.ci(i, j, k);
                        if (!(d.mask[c] & 1)) f[c] = d.t0[c];
                    }
                });
            }
        };
        advect(d.gas, 0.0f, true);
        advect(d.coarse, settleCoarse, true);
        advect(d.brick, settleCoarse, false);   // (a part of the coarse dust, already counted with it)
        advect(d.fine, settleFine, true);
    }
    forBricks([&](int i0, int i1, int j0, int j1, int k0, int k1) {
        for (int k = k0; k < k1; ++k) for (int j = j0; j < j1; ++j) for (int i = i0; i < i1; ++i) {
            const size_t c = d.ci(i, j, k);
            if (d.mask[c] & 1) {
                // whatever is left inside a cell that became solid (a wall rebuilt over it) is gone
                dissAcc += ((double)d.gas[c] + d.coarse[c] + d.fine[c]) * cv;
                d.gas[c] = d.coarse[c] = d.fine[c] = d.brick[c] = d.temp[c] = 0.0f;
                continue;
            }
            // deposition: dust that reaches a floor (solid below) sticks
            const bool floor = j > 0 && (d.mask[c - nx] & 1);
            const float kc = floor ? settleCoarse * ih : 0.0f, kf = floor ? settleFine * ih : 0.0f;
            const float oc = d.coarse[c], of = d.fine[c], og = d.gas[c];
            const float depC = oc * (1.0f - std::exp(-kc * dt)), depF = of * (1.0f - std::exp(-kf * dt));
            settledAcc += ((double)depC + depF) * cv;
            const float nc = (oc - depC) * dissCoarse, nf = (of - depF) * dissFine, ng = og * dissGas;
            dissAcc += ((double)(oc - depC) - nc + (of - depF) - nf + og - ng) * cv;
            d.gas[c] = ng; d.coarse[c] = nc; d.fine[c] = nf;
            d.brick[c] = std::min(nc, d.brick[c] * std::exp(-kc * dt) * dissCoarse);   // settles and thins with the coarse dust it is part of
            d.soot[c] = nsoot[c];
            d.temp[c] = ntemp[c] < 1e-3f ? 0.0f : ntemp[c];
        }
    });
    stats_.massIn += clampAcc; stats_.massClamped += clampAcc;   // mass the flux step made negative and the clamp set back to zero is a (numerical) source: booked as such
    stats_.massOut += outAcc;
    stats_.massSettled += settledAcc;
    stats_.massDissipated += dissAcc;

    lap(4);
    // ---- which bricks stay active: smoke, heat or motion (a halo of one brick is added at the next step)
    int activeCells = 0;
    double cullAcc = 0.0;
    std::fill(d.act2.begin(), d.act2.end(), 0);
    for (int bk = 0; bk < d.bz; ++bk) for (int bj = 0; bj < d.by; ++bj) for (int bi = 0; bi < d.bx; ++bi) {
        if (!use[(size_t)d.bIdx(bi, bj, bk)]) continue;
        bool any = false;
        for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB) && !any; ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB) && !any; ++j) for (int i = bi * kB; i < std::min(nx, (bi + 1) * kB); ++i) {
            const size_t c = d.ci(i, j, k);
            if (d.gas[c] + d.coarse[c] + d.fine[c] > 2e-4f || d.temp[c] > 0.02f) { any = true; break; }
        }
        if (any) { d.act2[(size_t)d.bIdx(bi, bj, bk)] = 1; activeCells += kB * kB * kB; }
        else {
            // a brick that has thinned out to nothing: the last traces are cleared (and counted) so the books stay exact
            for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB); ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB); ++j) for (int i = bi * kB; i < std::min(nx, (bi + 1) * kB); ++i) {
                const size_t c = d.ci(i, j, k);
                cullAcc += ((double)d.gas[c] + d.coarse[c] + d.fine[c]) * cv;
                d.gas[c] = d.coarse[c] = d.fine[c] = d.brick[c] = d.temp[c] = 0.0f;
            }
        }
    }
    // active-cell budget: past it the thinnest bricks are dropped (their smoke is simply gone)
    const int cap = std::max(8 * kB * kB * kB, (int)((float)qp_.maxActiveCells * capScale_));
    if (activeCells > cap) {
        std::vector<std::pair<float, int>> bd;
        for (int b = 0; b < nb; ++b) if (d.act2[(size_t)b]) {
            const int bk = b / (d.bx * d.by), bj = (b / d.bx) % d.by, bi = b % d.bx;
            float m = 0.0f;
            for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB); ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB); ++j) for (int i = bi * kB; i < std::min(nx, (bi + 1) * kB); ++i) {
                const size_t c = d.ci(i, j, k); m += d.gas[c] + d.coarse[c] + d.fine[c];
            }
            bd.push_back({m, b});
        }
        std::sort(bd.begin(), bd.end());
        for (size_t n2 = 0; n2 < bd.size() && activeCells > cap; ++n2, activeCells -= kB * kB * kB) {
            const int b = bd[n2].second;
            const int bk = b / (d.bx * d.by), bj = (b / d.bx) % d.by, bi = b % d.bx;
            for (int k = bk * kB; k < std::min(nz, (bk + 1) * kB); ++k) for (int j = bj * kB; j < std::min(ny, (bj + 1) * kB); ++j) for (int i = bi * kB; i < std::min(nx, (bi + 1) * kB); ++i) {
                const size_t c = d.ci(i, j, k);
                cullAcc += ((double)d.gas[c] + d.coarse[c] + d.fine[c]) * cv;
                d.gas[c] = d.coarse[c] = d.fine[c] = d.brick[c] = d.temp[c] = 0.0f;
            }
            d.act2[(size_t)b] = 0;
        }
    }
    stats_.massDissipated += cullAcc;
    d.act.swap(d.act2);
    lap(5);
    if (activeCells > 0) d.idle = std::min(d.idle, 1.0f);
    ++d.version;
}

// -------------------------------------------------------------------------------------------------- export

bool VolumeSmoke::domainView(int i, DomainView& v) const {
    if (i < 0 || i >= (int)domains_.size()) return false;
    const Domain* d = domains_[(size_t)i];
    v.origin = d->origin; v.cellM = d->h; v.nx = d->nx; v.ny = d->ny; v.nz = d->nz; v.version = d->version;
    int mn[3] = {1 << 30, 1 << 30, 1 << 30}, mx[3] = {-1, -1, -1};
    for (int bk = 0; bk < d->bz; ++bk) for (int bj = 0; bj < d->by; ++bj) for (int bi = 0; bi < d->bx; ++bi) {
        if (!d->act[(size_t)d->bIdx(bi, bj, bk)]) continue;
        mn[0] = std::min(mn[0], bi * kB); mx[0] = std::max(mx[0], (bi + 1) * kB);
        mn[1] = std::min(mn[1], bj * kB); mx[1] = std::max(mx[1], (bj + 1) * kB);
        mn[2] = std::min(mn[2], bk * kB); mx[2] = std::max(mx[2], (bk + 1) * kB);
    }
    const int dims[3] = {d->nx, d->ny, d->nz};
    for (int a = 0; a < 3; ++a) {
        if (mx[a] < 0) { v.cropMin[a] = 0; v.cropDims[a] = 0; continue; }
        const int lo = std::max(0, mn[a] - 1), hi = std::min(dims[a], mx[a] + 1);
        v.cropMin[a] = lo; v.cropDims[a] = hi - lo;
    }
    if (mx[0] < 0) v.cropDims[0] = v.cropDims[1] = v.cropDims[2] = 0;
    return true;
}

void VolumeSmoke::packVolume(int i, std::vector<uint8_t>& rgba, std::vector<uint8_t>& heat8) const {
    DomainView v;
    rgba.clear(); heat8.clear();
    if (!domainView(i, v) || v.cropDims[0] <= 0) return;
    const Domain* d = domains_[(size_t)i];
    const int cx = v.cropDims[0], cy = v.cropDims[1], cz = v.cropDims[2];
    rgba.assign((size_t)cx * cy * cz * 4, 0);
    heat8.assign((size_t)cx * cy * cz * 2, 0);
    auto enc = [](float x) { return (uint8_t)std::clamp((int)std::lround(x / kDensityFull * 255.0f), 0, 255); };
    size_t o = 0;
    for (int k = 0; k < cz; ++k) for (int j = 0; j < cy; ++j) for (int ii = 0; ii < cx; ++ii, ++o) {
        const size_t n = d->ci(v.cropMin[0] + ii, v.cropMin[1] + j, v.cropMin[2] + k);
        rgba[o * 4 + 0] = enc(d->gas[n]);
        rgba[o * 4 + 1] = enc(d->coarse[n]);
        rgba[o * 4 + 2] = enc(d->fine[n]);
        rgba[o * 4 + 3] = (uint8_t)std::clamp((int)std::lround(d->soot[n] * 255.0f), 0, 255);
        heat8[o * 2 + 0] = (uint8_t)std::clamp((int)std::lround(d->temp[n] * 0.5f * 255.0f), 0, 255);
        heat8[o * 2 + 1] = d->coarse[n] > 1e-6f ? (uint8_t)std::clamp((int)std::lround(d->brick[n] / d->coarse[n] * 255.0f), 0, 255) : 0;
    }
}

}  // namespace ag
