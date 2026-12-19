#include "fx/SmokeField.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "core/Log.h"
#include "destruction/Destruction.h"
#include "fx/Particles.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

namespace {
constexpr size_t kTotalCells = (size_t)SmokeField::kNx * SmokeField::kNy * SmokeField::kNz;
}

SmokeField::SmokeField() {
    dens_.assign(kTotalCells, 0.0f);
    nextDens_.assign(kTotalCells, 0.0f);
    temp_.assign(kTotalCells, 0.0f);
    nextTemp_.assign(kTotalCells, 0.0f);
    soot_.assign(kTotalCells, 0.0f);
    nextSoot_.assign(kTotalCells, 0.0f);
    vx_.assign(kTotalCells, 0.0f);
    vy_.assign(kTotalCells, 0.0f);
    vz_.assign(kTotalCells, 0.0f);
    nvx_.assign(kTotalCells, 0.0f);
    nvy_.assign(kTotalCells, 0.0f);
    nvz_.assign(kTotalCells, 0.0f);
    div_.assign(kTotalCells, 0.0f);
    press_.assign(kTotalCells, 0.0f);
    solid_.assign(kTotalCells, 0);
    skyOpen_.assign(kTotalCells, 1);
}

void SmokeField::clear() {
    active_ = false;
    std::fill(dens_.begin(), dens_.end(), 0.0f);
    std::fill(temp_.begin(), temp_.end(), 0.0f);
    std::fill(soot_.begin(), soot_.end(), 0.0f);
    std::fill(vx_.begin(), vx_.end(), 0.0f);
    std::fill(vy_.begin(), vy_.end(), 0.0f);
    std::fill(vz_.begin(), vz_.end(), 0.0f);
    std::fill(press_.begin(), press_.end(), 0.0f);
    minX_ = kNx; maxX_ = -1;
    minY_ = kNy; maxY_ = -1;
    minZ_ = kNz; maxZ_ = -1;
    stats_ = SmokeStats{};
    ++version_;
}

uint8_t SmokeField::sampleSolidCell(int ix, int iy, int iz, const VoxelWorld& voxels, const TerrainSystem& terrain) const {
    const float wx = originX_ + (ix + 0.5f) * kCellM;
    const float wy = originY_ + (iy + 0.5f) * kCellM;
    const float wz = originZ_ + (iz + 0.5f) * kCellM;
    if (wy <= terrain.height(wx, wz) + 0.05f) return 1;

    // Adapt to active world voxel size VS (0.125m -> 4x4x4, 0.25m -> 2x2x2)
    const int n = std::clamp((int)std::lround(kCellM / VS), 1, 4);
    const int vx0 = (int)std::floor((originX_ + ix * kCellM) / VS + 0.001f);
    const int vy0 = (int)std::floor((originY_ + iy * kCellM) / VS + 0.001f);
    const int vz0 = (int)std::floor((originZ_ + iz * kCellM) / VS + 0.001f);
    int solidCount = 0;
    const int stride = (n >= 4) ? 2 : 1;
    int samples = 0;
    for (int dy = 0; dy < n; dy += stride)
        for (int dz = 0; dz < n; dz += stride)
            for (int dx = 0; dx < n; dx += stride) {
                ++samples;
                if (voxels.get(vx0 + dx, vy0 + dy, vz0 + dz) != 0) ++solidCount;
            }
    return solidCount >= std::max(1, samples / 3) ? 1 : 0;
}

void SmokeField::refreshSolids(const VoxelWorld& voxels, const TerrainSystem& terrain,
                               int x0, int y0, int z0, int x1, int y1, int z1) {
    x0 = std::max(0, x0); y0 = std::max(0, y0); z0 = std::max(0, z0);
    x1 = std::min(kNx - 1, x1); y1 = std::min(kNy - 1, y1); z1 = std::min(kNz - 1, z1);
    for (int iz = z0; iz <= z1; ++iz) {
        for (int ix = x0; ix <= x1; ++ix) {
            bool blockedAbove = false;
            for (int iy = kNy - 1; iy >= 0; --iy) {
                if (iy >= y0 && iy <= y1) {
                    uint8_t s = sampleSolidCell(ix, iy, iz, voxels, terrain);
                    solid_[idx(ix, iy, iz)] = s;
                    if (s) {
                        dens_[idx(ix, iy, iz)] = 0.0f;
                        temp_[idx(ix, iy, iz)] = 0.0f;
                        vx_[idx(ix, iy, iz)] = 0.0f;
                        vy_[idx(ix, iy, iz)] = 0.0f;
                        vz_[idx(ix, iy, iz)] = 0.0f;
                    }
                }
                if (solid_[idx(ix, iy, iz)]) blockedAbove = true;
                skyOpen_[idx(ix, iy, iz)] = blockedAbove ? 0 : 1;
            }
        }
    }
}

void SmokeField::anchorAround(const Vec3& wp, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    float cx = std::floor(wp.x / kCellM) * kCellM - (kNx * 0.5f) * kCellM;
    float cz = std::floor(wp.z / kCellM) * kCellM - (kNz * 0.5f) * kCellM;
    float ground = terrain.height(wp.x, wp.z);
    float cy = std::floor((std::min(wp.y - 3.0f, ground - 1.0f)) / kCellM) * kCellM;
    originX_ = cx;
    originY_ = cy;
    originZ_ = cz;
    refreshSolids(voxels, terrain, 0, 0, 0, kNx - 1, kNy - 1, kNz - 1);
    active_ = true;
    solidSyncAccum_ = 0.0f;
}

void SmokeField::notifyWorldCarved(const Vec3& mn, const Vec3& mx, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (!active_) return;
    int x0 = (int)std::floor((mn.x - originX_) / kCellM) - 1;
    int y0 = (int)std::floor((mn.y - originY_) / kCellM) - 1;
    int z0 = (int)std::floor((mn.z - originZ_) / kCellM) - 1;
    int x1 = (int)std::floor((mx.x - originX_) / kCellM) + 1;
    int y1 = (int)std::floor((mx.y - originY_) / kCellM) + 1;
    int z1 = (int)std::floor((mx.z - originZ_) / kCellM) + 1;
    if (x1 < 0 || x0 >= kNx || y1 < 0 || y0 >= kNy || z1 < 0 || z0 >= kNz) return;
    refreshSolids(voxels, terrain, x0, y0, z0, x1, y1, z1);
}

void SmokeField::inject(const Vec3& wp, float density, float temp, float soot, const Vec3& vel, float radiusM,
                        const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (density <= 0.0f && length2(vel) <= 1e-6f) return;
    if (!active_) anchorAround(wp, voxels, terrain);

    const float rCells = std::max(0.5f, radiusM / kCellM);
    const int cx = (int)std::floor((wp.x - originX_) / kCellM);
    const int cy = (int)std::floor((wp.y - originY_) / kCellM);
    const int cz = (int)std::floor((wp.z - originZ_) / kCellM);
    const int rad = (int)std::ceil(rCells);
    const int x0 = std::max(1, cx - rad), x1 = std::min(kNx - 2, cx + rad);
    const int y0 = std::max(1, cy - rad), y1 = std::min(kNy - 2, cy + rad);
    const int z0 = std::max(1, cz - rad), z1 = std::min(kNz - 2, cz + rad);
    if (x0 > x1 || y0 > y1 || z0 > z1) return;

    const float r2 = radiusM * radiusM;
    for (int iy = y0; iy <= y1; ++iy) {
        for (int iz = z0; iz <= z1; ++iz) {
            for (int ix = x0; ix <= x1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) continue;
                Vec3 cellPos(originX_ + (ix + 0.5f) * kCellM, originY_ + (iy + 0.5f) * kCellM, originZ_ + (iz + 0.5f) * kCellM);
                Vec3 d = cellPos - wp;
                float d2 = length2(d);
                if (d2 > r2) continue;
                float w = 1.0f - std::sqrt(d2) / std::max(0.05f, radiusM);
                float oldD = dens_[id];
                float addD = density * w;
                float newD = std::min(4.0f, oldD + addD);
                if (newD > 1e-5f) {
                    temp_[id] = std::min(2.5f, (temp_[id] * oldD + temp * addD) / newD);
                    soot_[id] = std::clamp((soot_[id] * oldD + soot * addD) / newD, 0.0f, 1.0f);
                }
                dens_[id] = newD;
                vx_[id] = std::clamp(vx_[id] + vel.x * w, -18.0f, 18.0f);
                vy_[id] = std::clamp(vy_[id] + vel.y * w, -18.0f, 18.0f);
                vz_[id] = std::clamp(vz_[id] + vel.z * w, -18.0f, 18.0f);
                minX_ = std::min(minX_, ix); maxX_ = std::max(maxX_, ix);
                minY_ = std::min(minY_, iy); maxY_ = std::max(maxY_, iy);
                minZ_ = std::min(minZ_, iz); maxZ_ = std::max(maxZ_, iz);
            }
        }
    }
}

void SmokeField::applyExtinguisher(const Vec3& origin, const Vec3& dirIn, float rangeM, float dt,
                                   const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (dt <= 0.0f) return;
    Vec3 dir = normalize(dirIn);
    if (!active_) anchorAround(origin + dir * 3.0f, voxels, terrain);

    const float stepM = 0.35f;
    for (float t = 0.4f; t <= rangeM; t += stepM) {
        Vec3 p = origin + dir * t;
        int ix = (int)std::floor((p.x - originX_) / kCellM);
        int iy = (int)std::floor((p.y - originY_) / kCellM);
        int iz = (int)std::floor((p.z - originZ_) / kCellM);
        if (ix >= 0 && ix < kNx && iy >= 0 && iy < kNy && iz >= 0 && iz < kNz && solid_[idx(ix, iy, iz)]) {
            // Stop at solid wall, but push along surface normal/away
            break;
        }
        float coneR = 0.45f + 0.14f * t;
        int rad = (int)std::ceil(coneR / kCellM);
        int x0 = std::max(1, ix - rad), x1 = std::min(kNx - 2, ix + rad);
        int y0 = std::max(1, iy - rad), y1 = std::min(kNy - 2, iy + rad);
        int z0 = std::max(1, iz - rad), z1 = std::min(kNz - 2, iz + rad);
        float force = std::max(4.0f, 24.0f * (1.0f - t / (rangeM + 1.0f)));
        for (int yy = y0; yy <= y1; ++yy) {
            for (int zz = z0; zz <= z1; ++zz) {
                for (int xx = x0; xx <= x1; ++xx) {
                    size_t id = idx(xx, yy, zz);
                    if (solid_[id]) continue;
                    Vec3 cp(originX_ + (xx + 0.5f) * kCellM, originY_ + (yy + 0.5f) * kCellM, originZ_ + (zz + 0.5f) * kCellM);
                    float d = length(cp - p);
                    if (d > coneR) continue;
                    float w = (1.0f - d / coneR);
                    // Push air & smoke strongly forward, cool hot smoke, and rapidly dilute/clear density & soot
                    vx_[id] = std::clamp(vx_[id] + dir.x * force * w * dt * 7.5f, -24.0f, 24.0f);
                    vy_[id] = std::clamp(vy_[id] + (dir.y * force - 0.5f) * w * dt * 7.5f, -24.0f, 24.0f);
                    vz_[id] = std::clamp(vz_[id] + dir.z * force * w * dt * 7.5f, -24.0f, 24.0f);
                    temp_[id] *= std::max(0.0f, 1.0f - 5.5f * w * dt);
                    dens_[id] *= std::max(0.0f, 1.0f - 4.6f * w * dt);
                    soot_[id] *= std::max(0.0f, 1.0f - 4.8f * w * dt);
                    minX_ = std::min(minX_, xx); maxX_ = std::max(maxX_, xx);
                    minY_ = std::min(minY_, yy); maxY_ = std::max(maxY_, yy);
                    minZ_ = std::min(minZ_, zz); maxZ_ = std::max(maxZ_, zz);
                }
            }
        }
    }
}

void SmokeField::projectVelocity(int x0, int y0, int z0, int x1, int y1, int z1) {
    const float inv2h = 0.5f / kCellM;
    for (int iy = y0; iy <= y1; ++iy) {
        for (int iz = z0; iz <= z1; ++iz) {
            for (int ix = x0; ix <= x1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) { div_[id] = 0.0f; press_[id] = 0.0f; continue; }
                auto velX = [&](int x) { return solid_[idx(x, iy, iz)] ? 0.0f : vx_[idx(x, iy, iz)]; };
                auto velY = [&](int y) { return solid_[idx(ix, y, iz)] ? 0.0f : vy_[idx(ix, y, iz)]; };
                auto velZ = [&](int z) { return solid_[idx(ix, iy, z)] ? 0.0f : vz_[idx(ix, iy, z)]; };
                float d = (velX(ix + 1) - velX(ix - 1) + velY(iy + 1) - velY(iy - 1) + velZ(iz + 1) - velZ(iz - 1)) * inv2h;
                float expand = dens_[id] * (0.55f + 0.95f * temp_[id]);
                div_[id] = (-d + expand) * (kCellM * kCellM);
                press_[id] *= 0.6f; // warm-start pressure
            }
        }
    }
    // 8 Gauss-Seidel pressure iterations with Neumann wall boundaries
    for (int iter = 0; iter < 16; ++iter) {
        for (int iy = y0; iy <= y1; ++iy) {
            for (int iz = z0; iz <= z1; ++iz) {
                for (int ix = x0; ix <= x1; ++ix) {
                    size_t id = idx(ix, iy, iz);
                    if (solid_[id]) continue;
                    float pc = press_[id];
                    float sum = 0.0f;
                    int openN = 0;
                    auto addNb = [&](size_t nid) {
                        if (!solid_[nid]) { sum += press_[nid]; ++openN; }
                    };
                    addNb(idx(ix - 1, iy, iz));
                    addNb(idx(ix + 1, iy, iz));
                    addNb(idx(ix, iy - 1, iz));
                    addNb(idx(ix, iy + 1, iz));
                    addNb(idx(ix, iy, iz - 1));
                    addNb(idx(ix, iy, iz + 1));
                    if (openN > 0) press_[id] = (div_[id] + sum) / (float)openN;
                    else press_[id] = pc;
                }
            }
        }
    }
    // Subtract pressure gradient
    for (int iy = y0; iy <= y1; ++iy) {
        for (int iz = z0; iz <= z1; ++iz) {
            for (int ix = x0; ix <= x1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) { vx_[id] = vy_[id] = vz_[id] = 0.0f; continue; }
                float pL = solid_[idx(ix - 1, iy, iz)] ? press_[id] : press_[idx(ix - 1, iy, iz)];
                float pR = solid_[idx(ix + 1, iy, iz)] ? press_[id] : press_[idx(ix + 1, iy, iz)];
                float pD = solid_[idx(ix, iy - 1, iz)] ? press_[id] : press_[idx(ix, iy - 1, iz)];
                float pU = solid_[idx(ix, iy + 1, iz)] ? press_[id] : press_[idx(ix, iy + 1, iz)];
                float pB = solid_[idx(ix, iy, iz - 1)] ? press_[id] : press_[idx(ix, iy, iz - 1)];
                float pF = solid_[idx(ix, iy, iz + 1)] ? press_[id] : press_[idx(ix, iy, iz + 1)];
                vx_[id] -= (pR - pL) * inv2h;
                vy_[id] -= (pU - pD) * inv2h;
                vz_[id] -= (pF - pB) * inv2h;
            }
        }
    }
}

void SmokeField::advectFields(float dt, int x0, int y0, int z0, int x1, int y1, int z1) {
    const float invH = 1.0f / kCellM;
    const float densDecay = std::exp(-0.045f * dt);
    const float tempDecay = std::exp(-0.22f * dt);
    const float velDecay = std::exp(-0.35f * dt);

    int nMinX = kNx, nMaxX = -1, nMinY = kNy, nMaxY = -1, nMinZ = kNz, nMaxZ = -1;
    int activeCells = 0;
    float totalDens = 0.0f, maxT = 0.0f;

    auto trilerp = [&](const std::vector<float>& f, float fx, float fy, float fz, size_t fallbackId) -> float {
        int ix0 = std::clamp((int)std::floor(fx), 0, kNx - 2);
        int iy0 = std::clamp((int)std::floor(fy), 0, kNy - 2);
        int iz0 = std::clamp((int)std::floor(fz), 0, kNz - 2);
        float tx = std::clamp(fx - ix0, 0.0f, 1.0f);
        float ty = std::clamp(fy - iy0, 0.0f, 1.0f);
        float tz = std::clamp(fz - iz0, 0.0f, 1.0f);
        auto s = [&](int x, int y, int z) {
            size_t sid = idx(x, y, z);
            return solid_[sid] ? f[fallbackId] : f[sid];
        };
        float c00 = s(ix0, iy0, iz0) * (1 - tx) + s(ix0 + 1, iy0, iz0) * tx;
        float c10 = s(ix0, iy0 + 1, iz0) * (1 - tx) + s(ix0 + 1, iy0 + 1, iz0) * tx;
        float c01 = s(ix0, iy0, iz0 + 1) * (1 - tx) + s(ix0 + 1, iy0, iz0 + 1) * tx;
        float c11 = s(ix0, iy0 + 1, iz0 + 1) * (1 - tx) + s(ix0 + 1, iy0 + 1, iz0 + 1) * tx;
        float c0 = c00 * (1 - ty) + c10 * ty;
        float c1 = c01 * (1 - ty) + c11 * ty;
        return c0 * (1 - tz) + c1 * tz;
    };

    for (int iy = y0; iy <= y1; ++iy) {
        for (int iz = z0; iz <= z1; ++iz) {
            for (int ix = x0; ix <= x1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) {
                    nextDens_[id] = nextTemp_[id] = nextSoot_[id] = 0.0f;
                    nvx_[id] = nvy_[id] = nvz_[id] = 0.0f;
                    continue;
                }
                float bx = (float)ix - vx_[id] * dt * invH;
                float by = (float)iy - vy_[id] * dt * invH;
                float bz = (float)iz - vz_[id] * dt * invH;
                bx = std::clamp(bx, 0.5f, (float)kNx - 1.5f);
                by = std::clamp(by, 0.5f, (float)kNy - 1.5f);
                bz = std::clamp(bz, 0.5f, (float)kNz - 1.5f);

                // Block tracing across solid walls: if source cell is solid, sample local cell
                int sxi = std::clamp((int)std::lround(bx), 0, kNx - 1);
                int syi = std::clamp((int)std::lround(by), 0, kNy - 1);
                int szi = std::clamp((int)std::lround(bz), 0, kNz - 1);
                if (solid_[idx(sxi, syi, szi)]) {
                    bx = (float)ix; by = (float)iy; bz = (float)iz;
                }

                float d = trilerp(dens_, bx, by, bz, id) * densDecay;
                float t = trilerp(temp_, bx, by, bz, id) * tempDecay;
                float st = trilerp(soot_, bx, by, bz, id);
                if (d < 0.0001f) {
                    d = 0.0f; t = 0.0f;
                } else {
                    ++activeCells;
                    totalDens += d;
                    maxT = std::max(maxT, t);
                    nMinX = std::min(nMinX, ix); nMaxX = std::max(nMaxX, ix);
                    nMinY = std::min(nMinY, iy); nMaxY = std::max(nMaxY, iy);
                    nMinZ = std::min(nMinZ, iz); nMaxZ = std::max(nMaxZ, iz);
                }
                nextDens_[id] = d;
                nextTemp_[id] = t;
                nextSoot_[id] = st;
                nvx_[id] = trilerp(vx_, bx, by, bz, id) * velDecay;
                nvy_[id] = trilerp(vy_, bx, by, bz, id) * velDecay;
                nvz_[id] = trilerp(vz_, bx, by, bz, id) * velDecay;
            }
        }
    }

    // Open-air turbulent diffusion (strictly blocked by solid_ walls)
    const float diffK = std::min(0.16f, 2.4f * dt);
    if (diffK > 1e-5f) {
        for (int iy = y0; iy <= y1; ++iy) {
            for (int iz = z0; iz <= z1; ++iz) {
                for (int ix = x0; ix <= x1; ++ix) {
                    size_t id = idx(ix, iy, iz);
                    if (solid_[id]) continue;
                    float c = nextDens_[id];
                    float sum = 0.0f;
                    int nb = 0;
                    auto addD = [&](size_t nid) {
                        if (!solid_[nid]) { sum += nextDens_[nid]; ++nb; }
                    };
                    addD(idx(ix - 1, iy, iz)); addD(idx(ix + 1, iy, iz));
                    addD(idx(ix, iy - 1, iz)); addD(idx(ix, iy + 1, iz));
                    addD(idx(ix, iy, iz - 1)); addD(idx(ix, iy, iz + 1));
                    if (nb > 0) {
                        float avg = sum / (float)nb;
                        float nd = c + (avg - c) * diffK * (float)nb;
                        dens_[id] = nd < 0.0001f ? 0.0f : nd;
                    } else {
                        dens_[id] = c;
                    }
                }
            }
        }
        // Recompute active bounds after diffusion
        for (int iy = y0; iy <= y1; ++iy)
            for (int iz = z0; iz <= z1; ++iz)
                for (int ix = x0; ix <= x1; ++ix) {
                    float nd = dens_[idx(ix, iy, iz)];
                    if (nd >= 0.0001f) {
                        nMinX = std::min(nMinX, ix); nMaxX = std::max(nMaxX, ix);
                        nMinY = std::min(nMinY, iy); nMaxY = std::max(nMaxY, iy);
                        nMinZ = std::min(nMinZ, iz); nMaxZ = std::max(nMaxZ, iz);
                    }
                }
    }

    for (int iy = y0; iy <= y1; ++iy) {
        for (int iz = z0; iz <= z1; ++iz) {
            size_t row = idx(x0, iy, iz);
            size_t cnt = (size_t)(x1 - x0 + 1);
            if (diffK <= 1e-5f) std::memcpy(&dens_[row], &nextDens_[row], cnt * sizeof(float));
            std::memcpy(&temp_[row], &nextTemp_[row], cnt * sizeof(float));
            std::memcpy(&soot_[row], &nextSoot_[row], cnt * sizeof(float));
            std::memcpy(&vx_[row], &nvx_[row], cnt * sizeof(float));
            std::memcpy(&vy_[row], &nvy_[row], cnt * sizeof(float));
            std::memcpy(&vz_[row], &nvz_[row], cnt * sizeof(float));
        }
    }

    minX_ = nMinX; maxX_ = nMaxX;
    minY_ = nMinY; maxY_ = nMaxY;
    minZ_ = nMinZ; maxZ_ = nMaxZ;
    stats_.activeCells = activeCells;
    stats_.totalDensity = totalDens;
    stats_.maxTemp = maxT;
    if (activeCells == 0) active_ = false;
}

void SmokeField::pushMovingBody(const Vec3& wp, const Vec3& vel, float radiusM) {
    if (!active_ || length2(vel) < 0.04f) return;
    float r = std::max(1.0f, radiusM);
    int bx0 = std::max(1, (int)std::floor((wp.x - r - originX_) / kCellM));
    int bx1 = std::min(kNx - 2, (int)std::floor((wp.x + r - originX_) / kCellM));
    int by0 = std::max(1, (int)std::floor((wp.y - r * 0.6f - originY_) / kCellM));
    int by1 = std::min(kNy - 2, (int)std::floor((wp.y + r - originY_) / kCellM));
    int bz0 = std::max(1, (int)std::floor((wp.z - r - originZ_) / kCellM));
    int bz1 = std::min(kNz - 2, (int)std::floor((wp.z + r - originZ_) / kCellM));
    if (bx0 > bx1 || by0 > by1 || bz0 > bz1) return;
    Vec3 vDir = normalize(vel);
    float spd = length(vel);
    for (int iy = by0; iy <= by1; ++iy) {
        for (int iz = bz0; iz <= bz1; ++iz) {
            for (int ix = bx0; ix <= bx1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) continue;
                Vec3 cp(originX_ + (ix + 0.5f) * kCellM, originY_ + (iy + 0.5f) * kCellM, originZ_ + (iz + 0.5f) * kCellM);
                Vec3 off = cp - wp;
                float d = length(off);
                if (d > r) continue;
                float w = 1.0f - d / r;
                Vec3 pushDir = (d > 0.1f) ? normalize(off) : vDir;
                Vec3 targetV = vel * 1.15f + pushDir * (spd * 0.55f) + Vec3(0, spd * 0.22f, 0);
                vx_[id] = std::clamp(vx_[id] + (targetV.x - vx_[id]) * std::min(1.0f, 0.75f * w), -22.0f, 22.0f);
                vy_[id] = std::clamp(vy_[id] + (targetV.y - vy_[id]) * std::min(1.0f, 0.75f * w), -22.0f, 22.0f);
                vz_[id] = std::clamp(vz_[id] + (targetV.z - vz_[id]) * std::min(1.0f, 0.75f * w), -22.0f, 22.0f);
                minX_ = std::min(minX_, ix); maxX_ = std::max(maxX_, ix);
                minY_ = std::min(minY_, iy); maxY_ = std::max(maxY_, iy);
                minZ_ = std::min(minZ_, iz); maxZ_ = std::max(maxZ_, iz);
            }
        }
    }
}

void SmokeField::step(float dt, const Vec3& focus, const Vec3& windXZ,
                      const VoxelWorld& voxels, const TerrainSystem& terrain, const Destruction& destruction) {
    if (dt <= 0.0f) return;
    simTime_ += dt;
    double t0 = nowSeconds();

    // Burning voxels continuously emit hot dark smoke into the 3D grid
    fireEmitAccum_ += dt;
    if (!destruction.burning().empty() && fireEmitAccum_ >= 0.1f) {
        int emitted = 0;
        for (const auto& kv : destruction.burning()) {
            if (emitted >= 24) break;
            int bx, by, bz;
            unpackVoxel(kv.first, bx, by, bz);
            Vec3 wp((bx + 0.5f) * VS, (by + 0.5f) * VS, (bz + 0.5f) * VS);
            if (length2(wp - focus) > 45.0f * 45.0f) continue;
            inject(wp + Vec3(0, 0.25f, 0), 0.42f * fireEmitAccum_ * 5.0f, 1.15f, 0.88f,
                   Vec3(0, 1.8f, 0), 0.85f, voxels, terrain);
            ++emitted;
        }
        fireEmitAccum_ = 0.0f;
    }

    if (!active_ || maxX_ < minX_) {
        stats_.lastStepMs = (float)((nowSeconds() - t0) * 1000.0);
        return;
    }

    solidSyncAccum_ += dt;
    if (solidSyncAccum_ >= 0.5f) {
        solidSyncAccum_ = 0.0f;
        refreshSolids(voxels, terrain,
                      std::max(0, minX_ - 2), std::max(0, minY_ - 2), std::max(0, minZ_ - 2),
                      std::min(kNx - 1, maxX_ + 2), std::min(kNy - 1, maxY_ + 2), std::min(kNz - 1, maxZ_ + 2));
    }

    const int x0 = std::max(1, minX_ - 2), x1 = std::min(kNx - 2, maxX_ + 2);
    const int y0 = std::max(1, minY_ - 2), y1 = std::min(kNy - 2, maxY_ + 2);
    const int z0 = std::max(1, minZ_ - 2), z1 = std::min(kNz - 2, maxZ_ + 2);

    // 1. Thermal buoyancy + height-sheared gusty open-sky wind
    const float kBuoyancy = 4.2f;
    float gustX = std::sin(simTime_ * 0.9f) * 0.65f + std::cos(simTime_ * 2.1f) * 0.30f;
    float gustZ = std::cos(simTime_ * 1.1f) * 0.55f + std::sin(simTime_ * 1.8f) * 0.25f;
    for (int iy = y0; iy <= y1; ++iy) {
        float hScale = 0.85f + 0.045f * (float)iy;
        Vec3 windAtH(windXZ.x * hScale + gustX, 0.0f, windXZ.z * hScale + gustZ);
        for (int iz = z0; iz <= z1; ++iz) {
            for (int ix = x0; ix <= x1; ++ix) {
                size_t id = idx(ix, iy, iz);
                if (solid_[id]) continue;
                float d = dens_[id];
                if (d > 0.005f) {
                    vy_[id] += (temp_[id] * kBuoyancy - 0.10f) * dt;
                    if (skyOpen_[id]) {
                        vx_[id] += (windAtH.x - vx_[id]) * std::min(1.0f, 1.45f * dt);
                        vz_[id] += (windAtH.z - vz_[id]) * std::min(1.0f, 1.45f * dt);
                    }
                }
            }
        }
    }

    // 1b. 3D Vorticity confinement (creates real curling lobes & eddies instead of a smooth cone)
    {
        const float inv2h = 0.5f / kCellM;
        const float epsVort = 2.6f * kCellM;
        for (int iy = y0; iy <= y1; ++iy) {
            for (int iz = z0; iz <= z1; ++iz) {
                for (int ix = x0; ix <= x1; ++ix) {
                    size_t id = idx(ix, iy, iz);
                    if (solid_[id] || dens_[id] < 0.008f) {
                        nvx_[id] = nvy_[id] = nvz_[id] = div_[id] = 0.0f;
                        continue;
                    }
                    float wx = ((vz_[idx(ix, iy + 1, iz)] - vz_[idx(ix, iy - 1, iz)]) -
                                (vy_[idx(ix, iy, iz + 1)] - vy_[idx(ix, iy, iz - 1)])) * inv2h;
                    float wy = ((vx_[idx(ix, iy, iz + 1)] - vx_[idx(ix, iy, iz - 1)]) -
                                (vz_[idx(ix + 1, iy, iz)] - vz_[idx(ix - 1, iy, iz)])) * inv2h;
                    float wz = ((vy_[idx(ix + 1, iy, iz)] - vy_[idx(ix - 1, iy, iz)]) -
                                (vx_[idx(ix, iy + 1, iz)] - vx_[idx(ix, iy - 1, iz)])) * inv2h;
                    nvx_[id] = wx; nvy_[id] = wy; nvz_[id] = wz;
                    div_[id] = std::sqrt(wx * wx + wy * wy + wz * wz);
                }
            }
        }
        for (int iy = y0 + 1; iy <= y1 - 1; ++iy) {
            for (int iz = z0 + 1; iz <= z1 - 1; ++iz) {
                for (int ix = x0 + 1; ix <= x1 - 1; ++ix) {
                    size_t id = idx(ix, iy, iz);
                    if (solid_[id] || dens_[id] < 0.008f) continue;
                    float gx = (div_[idx(ix + 1, iy, iz)] - div_[idx(ix - 1, iy, iz)]) * inv2h;
                    float gy = (div_[idx(ix, iy + 1, iz)] - div_[idx(ix, iy - 1, iz)]) * inv2h;
                    float gz = (div_[idx(ix, iy, iz + 1)] - div_[idx(ix, iy, iz - 1)]) * inv2h;
                    float glen = std::sqrt(gx * gx + gy * gy + gz * gz) + 1e-4f;
                    gx /= glen; gy /= glen; gz /= glen;
                    float wx = nvx_[id], wy = nvy_[id], wz = nvz_[id];
                    // N x omega
                    float fx = (gy * wz - gz * wy) * epsVort * dt;
                    float fy = (gz * wx - gx * wz) * epsVort * dt;
                    float fz = (gx * wy - gy * wx) * epsVort * dt;
                    vx_[id] = std::clamp(vx_[id] + fx, -20.0f, 20.0f);
                    vy_[id] = std::clamp(vy_[id] + fy, -20.0f, 20.0f);
                    vz_[id] = std::clamp(vz_[id] + fz, -20.0f, 20.0f);
                }
            }
        }
    }

    // 2. Moving VoxelBody wake/displacement coupling
    for (const auto& kv : destruction.bodies()) {
        const VoxelBody& b = *kv.second;
        if (!b.active || length2(b.vel) < 0.04f) continue;
        Vec3 wp = b.toWorld(b.mass.com);
        float r = std::max(1.0f, 0.5f * std::max({b.grid.sx, b.grid.sy, b.grid.sz}) * b.grid.vs + 0.75f);
        int bx0 = std::max(1, (int)std::floor((wp.x - r - originX_) / kCellM));
        int bx1 = std::min(kNx - 2, (int)std::floor((wp.x + r - originX_) / kCellM));
        int by0 = std::max(1, (int)std::floor((wp.y - r - originY_) / kCellM));
        int by1 = std::min(kNy - 2, (int)std::floor((wp.y + r - originY_) / kCellM));
        int bz0 = std::max(1, (int)std::floor((wp.z - r - originZ_) / kCellM));
        int bz1 = std::min(kNz - 2, (int)std::floor((wp.z + r - originZ_) / kCellM));
        if (bx0 > bx1 || by0 > by1 || bz0 > bz1) continue;
        float kCouple = std::min(1.0f, 6.0f * dt);
        for (int iy = by0; iy <= by1; ++iy)
            for (int iz = bz0; iz <= bz1; ++iz)
                for (int ix = bx0; ix <= bx1; ++ix) {
                    size_t id = idx(ix, iy, iz);
                    if (solid_[id]) continue;
                    vx_[id] += (b.vel.x - vx_[id]) * kCouple;
                    vy_[id] += (b.vel.y - vy_[id]) * kCouple;
                    vz_[id] += (b.vel.z - vz_[id]) * kCouple;
                    minX_ = std::min(minX_, ix); maxX_ = std::max(maxX_, ix);
                    minY_ = std::min(minY_, iy); maxY_ = std::max(maxY_, iy);
                    minZ_ = std::min(minZ_, iz); maxZ_ = std::max(maxZ_, iz);
                }
    }

    // 3. Incompressible pressure projection + semi-Lagrangian advection
    projectVelocity(x0, y0, z0, x1, y1, z1);
    advectFields(dt, x0, y0, z0, x1, y1, z1);
    stats_.lastStepMs = (float)((nowSeconds() - t0) * 1000.0);
}

bool SmokeField::inBounds(const Vec3& wp) const {
    if (!active_) return false;
    float fx = (wp.x - originX_) / kCellM;
    float fy = (wp.y - originY_) / kCellM;
    float fz = (wp.z - originZ_) / kCellM;
    return fx >= 0.0f && fx < (float)kNx && fy >= 0.0f && fy < (float)kNy && fz >= 0.0f && fz < (float)kNz;
}

static float sampleTrilerpField(const std::vector<float>& fld, const std::vector<uint8_t>& solid,
                                float fx, float fy, float fz) {
    fx = std::clamp(fx - 0.5f, 0.0f, (float)SmokeField::kNx - 1.001f);
    fy = std::clamp(fy - 0.5f, 0.0f, (float)SmokeField::kNy - 1.001f);
    fz = std::clamp(fz - 0.5f, 0.0f, (float)SmokeField::kNz - 1.001f);
    int x0 = (int)std::floor(fx), y0 = (int)std::floor(fy), z0 = (int)std::floor(fz);
    float tx = fx - x0, ty = fy - y0, tz = fz - z0;
    float sum = 0.0f, wsum = 0.0f;
    for (int dz = 0; dz <= 1; ++dz) {
        float wz = dz ? tz : (1.0f - tz);
        for (int dy = 0; dy <= 1; ++dy) {
            float wy = dy ? ty : (1.0f - ty);
            for (int dx = 0; dx <= 1; ++dx) {
                float wx = dx ? tx : (1.0f - tx);
                size_t id = ((size_t)(y0 + dy) * SmokeField::kNz + (size_t)(z0 + dz)) * SmokeField::kNx + (size_t)(x0 + dx);
                if (solid[id]) continue;
                float w = wx * wy * wz;
                sum += fld[id] * w;
                wsum += w;
            }
        }
    }
    return wsum > 1e-5f ? (sum / wsum) : 0.0f;
}

float SmokeField::densityAt(const Vec3& wp) const {
    if (!inBounds(wp)) return 0.0f;
    return sampleTrilerpField(dens_, solid_, (wp.x - originX_) / kCellM, (wp.y - originY_) / kCellM, (wp.z - originZ_) / kCellM);
}

float SmokeField::tempAt(const Vec3& wp) const {
    if (!inBounds(wp)) return 0.0f;
    return sampleTrilerpField(temp_, solid_, (wp.x - originX_) / kCellM, (wp.y - originY_) / kCellM, (wp.z - originZ_) / kCellM);
}

float SmokeField::sootAt(const Vec3& wp) const {
    if (!inBounds(wp)) return 0.0f;
    return sampleTrilerpField(soot_, solid_, (wp.x - originX_) / kCellM, (wp.y - originY_) / kCellM, (wp.z - originZ_) / kCellM);
}

Vec3 SmokeField::velocityAt(const Vec3& wp) const {
    if (!inBounds(wp)) return Vec3();
    float fx = (wp.x - originX_) / kCellM;
    float fy = (wp.y - originY_) / kCellM;
    float fz = (wp.z - originZ_) / kCellM;
    return Vec3(sampleTrilerpField(vx_, solid_, fx, fy, fz),
                sampleTrilerpField(vy_, solid_, fx, fy, fz),
                sampleTrilerpField(vz_, solid_, fx, fy, fz));
}

bool SmokeField::isSolidAt(const Vec3& wp) const {
    if (!active_) return false;
    int ix = (int)std::floor((wp.x - originX_) / kCellM);
    int iy = (int)std::floor((wp.y - originY_) / kCellM);
    int iz = (int)std::floor((wp.z - originZ_) / kCellM);
    if (ix < 0 || ix >= kNx || iy < 0 || iy >= kNy || iz < 0 || iz >= kNz) return false;
    return solid_[idx(ix, iy, iz)] != 0;
}

void SmokeField::packVolumeRGBA8(std::vector<uint8_t>& out) const {
    const size_t n = (size_t)kNx * kNy * kNz;
    out.resize(n * 4);
    for (size_t i = 0; i < n; ++i) {
        float d = std::clamp(dens_[i] * 0.5f, 0.0f, 1.0f);
        float t = std::clamp(temp_[i] * 0.6667f, 0.0f, 1.0f);
        float s = std::clamp(soot_[i], 0.0f, 1.0f);
        out[i * 4 + 0] = (uint8_t)std::lround(d * 255.0f);
        out[i * 4 + 1] = (uint8_t)std::lround(t * 255.0f);
        out[i * 4 + 2] = (uint8_t)std::lround(s * 255.0f);
        out[i * 4 + 3] = solid_[i] ? 255u : 0u;
    }
}

void SmokeField::appendInstances(const Vec3& camPos, std::vector<ParticleInstance>& out, uint32_t additiveCount, int smokeLevel) const {
    // SmokeField is now rendered directly as a 3D volumetric raymarched texture in Renderer.
    (void)camPos; (void)out; (void)additiveCount; (void)smokeLevel;
}

}  // namespace ag
