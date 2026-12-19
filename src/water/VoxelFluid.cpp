#include "water/VoxelFluid.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#include "game/WaterSim.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

namespace ag {

VoxelFluid::VoxelFluid() {
    const size_t n = (size_t)kNx * kNy * kNz;
    water_.assign(n, 0.0f);
    nextWater_.assign(n, 0.0f);
    solid_.assign(n, 0);
    speed_.assign(n, 0.0f);
    floorY_.assign((size_t)kNx * kNz, 0.0f);
}

void VoxelFluid::clear() {
    std::fill(water_.begin(), water_.end(), 0.0f);
    std::fill(nextWater_.begin(), nextWater_.end(), 0.0f);
    std::fill(solid_.begin(), solid_.end(), 0);
    std::fill(speed_.begin(), speed_.end(), 0.0f);
    active_ = false;
    minX_ = kNx; maxX_ = -1;
    minY_ = kNy; maxY_ = -1;
    minZ_ = kNz; maxZ_ = -1;
    stats_ = {};
}

uint8_t VoxelFluid::cellSolidType(int ix, int iy, int iz, const VoxelWorld& voxels, const TerrainSystem& terrain) const {
    float wx = originX_ + (ix + 0.5f) * kCellM;
    float wy = originY_ + (iy + 0.5f) * kCellM;
    float wz = originZ_ + (iz + 0.5f) * kCellM;

    // Below terrain surface is full solid ground
    if (wy < terrain.height(wx, wz) - 0.05f) return 2;

    // Inspect the 2x2x2 world voxel block corresponding to this 0.5m fluid cell,
    // separating lower (dy=0, +0.00..0.25m) and upper (dy=1, +0.25..0.50m) halves so
    // odd-voxel walls/rims (e.g. 1.25m tall) never create an invisible 25cm barrier above the wall.
    int vx0 = (int)std::floor((originX_ + ix * kCellM) / VS);
    int vy0 = (int)std::floor((originY_ + iy * kCellM) / VS);
    int vz0 = (int)std::floor((originZ_ + iz * kCellM) / VS);
    int lowerSolid = 0, upperSolid = 0;
    for (int dz = 0; dz < 2; ++dz) {
        for (int dx = 0; dx < 2; ++dx) {
            if (voxels.get(vx0 + dx, vy0,     vz0 + dz) != 0) ++lowerSolid;
            if (voxels.get(vx0 + dx, vy0 + 1, vz0 + dz) != 0) ++upperSolid;
        }
    }
    if (upperSolid >= 2) return 2;              // full 0.50 m solid cell
    if (lowerSolid >= 2) return 1;              // half-height solid (bottom 0.25 m only: rim/floor top)
    if (lowerSolid + upperSolid >= 2) return 2; // thin vertical wall spanning both halves
    return 0;
}

void VoxelFluid::anchorAround(const Vec3& wp, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    originX_ = std::floor((wp.x - kNx * kCellM * 0.5f) / kCellM) * kCellM;
    originY_ = std::floor((wp.y - kNy * kCellM * 0.35f) / kCellM) * kCellM;
    originZ_ = std::floor((wp.z - kNz * kCellM * 0.5f) / kCellM) * kCellM;
    std::fill(water_.begin(), water_.end(), 0.0f);
    std::fill(speed_.begin(), speed_.end(), 0.0f);
    minX_ = kNx; maxX_ = -1;
    minY_ = kNy; maxY_ = -1;
    minZ_ = kNz; maxZ_ = -1;
    active_ = true;
    // Cache exact terrain height across the 64x64 domain for smooth dipped shorelines
    for (int z = 0; z < kNz; ++z) {
        float wz = originZ_ + (z + 0.5f) * kCellM;
        for (int x = 0; x < kNx; ++x) {
            float wx = originX_ + (x + 0.5f) * kCellM;
            floorY_[(size_t)z * kNx + x] = terrain.height(wx, wz);
        }
    }
    // Populate initial solid map for the whole 64x40x64 domain
    for (int y = 0; y < kNy; ++y) {
        for (int z = 0; z < kNz; ++z) {
            for (int x = 0; x < kNx; ++x) {
                solid_[idx(x, y, z)] = cellSolidType(x, y, z, voxels, terrain);
            }
        }
    }
}

void VoxelFluid::refreshSolids(const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (!active_ || maxX_ < minX_) return;
    int x0 = std::max(0, minX_ - 2), x1 = std::min(kNx - 1, maxX_ + 2);
    int y0 = std::max(0, minY_ - 2), y1 = std::min(kNy - 1, maxY_ + 2);
    int z0 = std::max(0, minZ_ - 2), z1 = std::min(kNz - 1, maxZ_ + 2);
    for (int y = y0; y <= y1; ++y) {
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                uint8_t s = cellSolidType(x, y, z, voxels, terrain);
                size_t id = idx(x, y, z);
                solid_[id] = s;
                if (s) water_[id] = 0.0f;
            }
        }
    }
}

void VoxelFluid::inject(const Vec3& wp, float volumeM3, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (volumeM3 <= 0.0f) return;

    // Re-anchor if inactive or player moved far outside current 32x20x32m fluid volume
    if (!active_ ||
        wp.x < originX_ + 2.0f || wp.x > originX_ + (kNx - 2) * kCellM ||
        wp.y < originY_ + 1.0f || wp.y > originY_ + (kNy - 2) * kCellM ||
        wp.z < originZ_ + 2.0f || wp.z > originZ_ + (kNz - 2) * kCellM) {
        anchorAround(wp, voxels, terrain);
    }

    int ix = std::clamp((int)std::floor((wp.x - originX_) / kCellM), 1, kNx - 2);
    int iy = std::clamp((int)std::floor((wp.y - originY_) / kCellM), 1, kNy - 2);
    int iz = std::clamp((int)std::floor((wp.z - originZ_) / kCellM), 1, kNz - 2);

    // If hit point is slightly inside a solid surface, step up 1..2 cells into open air
    for (int k = 0; k < 3 && iy < kNy - 2 && solid_[idx(ix, iy, iz)]; ++k) ++iy;
    if (solid_[idx(ix, iy, iz)]) return;

    const float cellVol = kCellM * kCellM * kCellM;  // 0.125 m^3
    float addAmt = volumeM3 / cellVol;

    // Distribute into target cell and push overflow upward if cell becomes > 1.0
    int cy = iy;
    while (addAmt > 1e-4f && cy < kNy - 1 && !solid_[idx(ix, cy, iz)]) {
        size_t id = idx(ix, cy, iz);
        float space = std::max(0.0f, 1.35f - water_[id]);
        float put = std::min(addAmt, space);
        water_[id] += put;
        speed_[id] = std::min(4.0f, speed_[id] + 1.2f);
        addAmt -= put;
        minX_ = std::min(minX_, ix); maxX_ = std::max(maxX_, ix);
        minY_ = std::min(minY_, cy); maxY_ = std::max(maxY_, cy);
        minZ_ = std::min(minZ_, iz); maxZ_ = std::max(maxZ_, iz);
        ++cy;
    }
}

void VoxelFluid::step(float dt, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (!active_ || maxX_ < minX_) {
        stats_.lastStepMs = 0.0f;
        return;
    }
    auto t0 = std::chrono::steady_clock::now();

    solidSyncAccum_ += dt;
    if (solidSyncAccum_ >= 0.15f) {
        solidSyncAccum_ = 0.0f;
        refreshSolids(voxels, terrain);
    }

    const int substeps = 3;
    for (int s = 0; s < substeps; ++s) {
        int x0 = std::max(1, minX_ - 1), x1 = std::min(kNx - 2, maxX_ + 1);
        int y0 = std::max(0, minY_ - 1), y1 = std::min(kNy - 2, maxY_ + 1);
        int z0 = std::max(1, minZ_ - 1), z1 = std::min(kNz - 2, maxZ_ + 1);

        // Copy active region to scratch buffer
        for (int y = y0; y <= y1; ++y) {
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) {
                    size_t id = idx(x, y, z);
                    nextWater_[id] = water_[id];
                    speed_[id] *= 0.90f;
                }
            }
        }

        // Bottom-up sweep: gravity + horizontal pressure equalization + upward overflow
        for (int y = y0; y <= y1; ++y) {
            for (int z = z0; z <= z1; ++z) {
                for (int x = x0; x <= x1; ++x) {
                    size_t id = idx(x, y, z);
                    if (solid_[id]) continue;
                    float w = water_[id];
                    if (w < 1e-4f) continue;

                    float rem = w;

                    // 1. Gravity: fall into open cell below
                    if (y > 0) {
                        size_t bid = idx(x, y - 1, z);
                        if (!solid_[bid]) {
                            float belowW = nextWater_[bid];
                            float space = std::max(0.0f, 1.0f - belowW);
                            if (space > 1e-4f) {
                                float flow = std::min(rem, space);
                                nextWater_[id] -= flow;
                                nextWater_[bid] += flow;
                                speed_[bid] = std::min(5.0f, speed_[bid] + flow * 3.0f);
                                rem -= flow;
                            }
                        }
                    }

                    if (rem < 1e-4f) continue;

                    // 2. Horizontal equalization with 4 neighbors when supported below (or nearly full)
                    bool supported = (y == 0) || solid_[idx(x, y - 1, z)] || (nextWater_[idx(x, y - 1, z)] >= 0.92f);
                    if (supported) {
                        // hydrostatic head: the full cells stacked above push the water out of a
                        // breach faster the deeper it is (Torricelli: v = sqrt(2 g h))
                        int head = 0;
                        for (int yy = y + 1; yy < kNy && head < 16; ++yy) {
                            size_t hid = idx(x, yy, z);
                            if (solid_[hid] || water_[hid] < 0.85f) break;
                            ++head;
                        }
                        const float headGain = std::sqrt(1.0f + (float)head);
                        static const int dx[4] = {-1, 1, 0, 0};
                        static const int dz[4] = {0, 0, -1, 1};
                        float totalDiff = 0.0f;
                        float diffs[4] = {0, 0, 0, 0};
                        size_t nids[4] = {0, 0, 0, 0};
                        for (int k = 0; k < 4; ++k) {
                            int nx = x + dx[k], nz = z + dz[k];
                            size_t nid = idx(nx, y, nz);
                            nids[k] = nid;
                            uint8_t nsol = solid_[nid];
                            if (nsol == 2) continue;
                            if (nsol == 1) {
                                // Half-height wall rim (top at +0.25m = w 0.50): watertight below 0.48,
                                // spills realistically over the rim once water exceeds the actual wall height.
                                const float rimW = 0.48f;
                                if (rem > rimW + 1e-4f) {
                                    int bx = nx + dx[k], bz = nz + dz[k];
                                    if (bx >= 1 && bx <= kNx - 2 && bz >= 1 && bz <= kNz - 2) {
                                        size_t bid = idx(bx, y, bz);
                                        if (solid_[bid] == 0) {
                                            float spillHead = rem - rimW;
                                            float bSpace = std::max(0.0f, 1.0f - water_[bid]);
                                            float d = std::min(spillHead, bSpace);
                                            if (d > 1e-4f) {
                                                nids[k] = bid;
                                                diffs[k] = d * 1.6f;
                                                totalDiff += diffs[k];
                                            }
                                        }
                                    }
                                }
                                continue;
                            }
                            float nw = water_[nid];
                            if (rem > nw + 1e-4f) {
                                diffs[k] = rem - nw;
                                totalDiff += diffs[k];
                            }
                        }
                        if (totalDiff > 1e-4f) {
                            float maxOut = std::min(rem * (head > 0 ? 0.9f : 0.65f), totalDiff * 0.24f * headGain);
                            for (int k = 0; k < 4; ++k) {
                                if (diffs[k] <= 0.0f) continue;
                                float flow = maxOut * (diffs[k] / totalDiff);
                                nextWater_[id] -= flow;
                                nextWater_[nids[k]] += flow;
                                speed_[nids[k]] = std::min(5.0f, speed_[nids[k]] + flow * 4.0f);
                                rem -= flow;
                            }
                        }
                    }

                    // 3. Upward hydrostatic overflow when over-compressed (> 1.0)
                    if (nextWater_[id] > 1.0f && y + 1 < kNy) {
                        size_t uid = idx(x, y + 1, z);
                        if (!solid_[uid]) {
                            float excess = nextWater_[id] - 1.0f;
                            nextWater_[id] = 1.0f;
                            nextWater_[uid] += excess;
                        }
                    }
                }
            }
        }

        // Commit + recompute tight active bounding box + drain at outer domain edges
        int nMinX = kNx, nMaxX = -1, nMinY = kNy, nMaxY = -1, nMinZ = kNz, nMaxZ = -1;
        for (int y = std::max(0, y0 - 1); y <= std::min(kNy - 1, y1 + 1); ++y) {
            for (int z = std::max(0, z0 - 1); z <= std::min(kNz - 1, z1 + 1); ++z) {
                for (int x = std::max(0, x0 - 1); x <= std::min(kNx - 1, x1 + 1); ++x) {
                    size_t id = idx(x, y, z);
                    float w = nextWater_[id];
                    if (solid_[id] || !std::isfinite(w) || w < 0.0004f) w = 0.0f;
                    // Open outflow at outer horizontal walls of the 32x32m fluid box
                    if (x == 0 || x == kNx - 1 || z == 0 || z == kNz - 1) w = 0.0f;
                    if (w > 1.35f) w = 1.35f;
                    water_[id] = w;
                    if (w > 0.0004f) {
                        nMinX = std::min(nMinX, x); nMaxX = std::max(nMaxX, x);
                        nMinY = std::min(nMinY, y); nMaxY = std::max(nMaxY, y);
                        nMinZ = std::min(nMinZ, z); nMaxZ = std::max(nMaxZ, z);
                    }
                }
            }
        }
        minX_ = nMinX; maxX_ = nMaxX;
        minY_ = nMinY; maxY_ = nMaxY;
        minZ_ = nMinZ; maxZ_ = nMaxZ;
        if (maxX_ < minX_) {
            active_ = false;
            break;
        }
    }

    // Waterfalls: columns where water leaves a ledge and falls through open air
    falls_.clear();
    float fallFlow = 0;
    if (active_ && maxX_ >= minX_) {
        for (int z = minZ_; z <= maxZ_; ++z) {
            for (int x = minX_; x <= maxX_; ++x) {
                for (int y = maxY_; y >= std::max(1, minY_); --y) {
                    size_t id = idx(x, y, z);
                    float w = water_[id];
                    if (w < 0.03f || solid_[id]) continue;
                    size_t bid = idx(x, y - 1, z);
                    if (solid_[bid] || water_[bid] >= 0.6f) continue;
                    // the top of a falling column: the cell above holds water standing on something
                    // (a ledge) or is part of the same stream
                    bool fromLedge = y + 1 < kNy && !solid_[idx(x, y + 1, z)] && water_[idx(x, y + 1, z)] < 0.03f;
                    if (!fromLedge) continue;
                    int yl = y - 1;
                    float flow = 0;
                    while (yl > 0 && !solid_[idx(x, yl, z)] && water_[idx(x, yl, z)] < 0.6f) { flow += water_[idx(x, yl, z)]; --yl; }
                    if (y - yl < 3) break;   // a drop of a metre or more
                    flow += w;
                    Vec3 top(originX_ + (x + 0.5f) * kCellM, originY_ + (y + 0.5f) * kCellM, originZ_ + (z + 0.5f) * kCellM);
                    Vec3 land(top.x, originY_ + (yl + 1.0f) * kCellM, top.z);
                    falls_.push_back({top, land, flow});
                    fallFlow += flow;
                    break;
                }
            }
        }
        if (falls_.size() > 48) {
            std::partial_sort(falls_.begin(), falls_.begin() + 48, falls_.end(), [](const FluidFall& a, const FluidFall& b) { return a.flow > b.flow; });
            falls_.resize(48);
        }
    }
    stats_.fallingColumns = (int)falls_.size();
    stats_.fallFlow = fallFlow;

    // Update stats
    int wet = 0;
    float vol = 0.0f;
    float maxCol = 0.0f;
    const float cellVol = kCellM * kCellM * kCellM;
    if (active_ && maxX_ >= minX_) {
        for (int z = minZ_; z <= maxZ_; ++z) {
            for (int x = minX_; x <= maxX_; ++x) {
                float colH = 0.0f;
                for (int y = minY_; y <= maxY_; ++y) {
                    float w = water_[idx(x, y, z)];
                    if (w > 0.01f) {
                        ++wet;
                        vol += w * cellVol;
                        colH += std::min(1.0f, w) * kCellM;
                    }
                }
                if (colH > maxCol) maxCol = colH;
            }
        }
    }
    auto t1 = std::chrono::steady_clock::now();
    stats_.activeCells = wet;
    stats_.totalVolumeM3 = vol;
    stats_.maxColumnDepthM = maxCol;
    stats_.lastStepMs = (float)std::chrono::duration<double, std::milli>(t1 - t0).count();
}

float VoxelFluid::waterDepthAt(float wx, float wz) const {
    if (!active_ || maxX_ < minX_) return 0.0f;
    int ix = (int)std::floor((wx - originX_) / kCellM);
    int iz = (int)std::floor((wz - originZ_) / kCellM);
    if (ix < 0 || ix >= kNx || iz < 0 || iz >= kNz) return 0.0f;
    float sum = 0.0f;
    for (int y = minY_; y <= maxY_; ++y) {
        sum += std::min(1.0f, water_[idx(ix, y, iz)]) * kCellM;
    }
    return sum;
}

float VoxelFluid::waterAmountAt(const Vec3& wp) const {
    if (!active_ || maxX_ < minX_) return 0.0f;
    int ix = (int)std::floor((wp.x - originX_) / kCellM);
    int iy = (int)std::floor((wp.y - originY_) / kCellM);
    int iz = (int)std::floor((wp.z - originZ_) / kCellM);
    if (ix < 0 || ix >= kNx || iy < 0 || iy >= kNy || iz < 0 || iz >= kNz) return 0.0f;
    return water_[idx(ix, iy, iz)];
}

bool VoxelFluid::isPointSubmerged(const Vec3& wp) const {
    if (!active_ || maxX_ < minX_) return false;
    int ix = (int)std::floor((wp.x - originX_) / kCellM);
    int iy = (int)std::floor((wp.y - originY_) / kCellM);
    int iz = (int)std::floor((wp.z - originZ_) / kCellM);
    if (ix < 0 || ix >= kNx || iy < 0 || iy >= kNy || iz < 0 || iz >= kNz) return false;
    float w = water_[idx(ix, iy, iz)];
    if (w > 0.02f) {
        bool aboveWet = (iy + 1 < kNy && water_[idx(ix, iy + 1, iz)] > 0.05f);
        if (aboveWet) return true;
        float surfY = originY_ + iy * kCellM + std::min(1.0f, w) * kCellM;
        if (iy > 0 && solid_[idx(ix, iy - 1, iz)] == 1) surfY -= 0.25f;
        if (wp.y < surfY - 0.02f) return true;
    }
    // Check cell right below in case camera is in the top half of a rim-clamped column
    if (iy > 0 && water_[idx(ix, iy - 1, iz)] > 0.90f && iy < kNy && water_[idx(ix, iy, iz)] > 0.02f) {
        return true;
    }
    return false;
}

bool VoxelFluid::saveToStream(std::ostream& os) const {
    uint8_t act = active_ ? 1 : 0;
    os.write((const char*)&act, 1);
    if (!act) return (bool)os;
    os.write((const char*)&originX_, sizeof(float));
    os.write((const char*)&originY_, sizeof(float));
    os.write((const char*)&originZ_, sizeof(float));
    std::vector<uint32_t> cellIds;
    std::vector<float> cellVals;
    const size_t total = (size_t)kNx * kNy * kNz;
    for (size_t i = 0; i < total; ++i) {
        if (water_[i] > 0.0005f) {
            cellIds.push_back((uint32_t)i);
            cellVals.push_back(water_[i]);
        }
    }
    uint32_t count = (uint32_t)cellIds.size();
    os.write((const char*)&count, sizeof(uint32_t));
    if (count > 0) {
        os.write((const char*)cellIds.data(), (std::streamsize)(count * sizeof(uint32_t)));
        os.write((const char*)cellVals.data(), (std::streamsize)(count * sizeof(float)));
    }
    return (bool)os;
}

bool VoxelFluid::loadFromStream(std::istream& is, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    clear();
    uint8_t act = 0;
    is.read((char*)&act, 1);
    if (!is || !act) return (bool)is;
    is.read((char*)&originX_, sizeof(float));
    is.read((char*)&originY_, sizeof(float));
    is.read((char*)&originZ_, sizeof(float));
    uint32_t count = 0;
    is.read((char*)&count, sizeof(uint32_t));
    const size_t total = (size_t)kNx * kNy * kNz;
    if (!is || count > total) return false;
    std::vector<uint32_t> cellIds(count);
    std::vector<float> cellVals(count);
    if (count > 0) {
        is.read((char*)cellIds.data(), (std::streamsize)(count * sizeof(uint32_t)));
        is.read((char*)cellVals.data(), (std::streamsize)(count * sizeof(float)));
        if (!is) return false;
    }
    for (int z = 0; z < kNz; ++z) {
        float wz = originZ_ + (z + 0.5f) * kCellM;
        for (int x = 0; x < kNx; ++x) {
            float wx = originX_ + (x + 0.5f) * kCellM;
            floorY_[(size_t)z * kNx + x] = terrain.height(wx, wz);
        }
    }
    for (int y = 0; y < kNy; ++y) {
        for (int z = 0; z < kNz; ++z) {
            for (int x = 0; x < kNx; ++x) {
                solid_[idx(x, y, z)] = cellSolidType(x, y, z, voxels, terrain);
            }
        }
    }
    int nMinX = kNx, nMaxX = -1, nMinY = kNy, nMaxY = -1, nMinZ = kNz, nMaxZ = -1;
    int wet = 0;
    float vol = 0.0f;
    const float cellVol = kCellM * kCellM * kCellM;
    for (uint32_t k = 0; k < count; ++k) {
        uint32_t id = cellIds[k];
        float w = cellVals[k];
        if (id >= total || !std::isfinite(w) || w <= 0.0005f || solid_[id]) continue;
        water_[id] = std::min(1.35f, w);
        int x = (int)(id % kNx);
        int z = (int)((id / kNx) % kNz);
        int y = (int)(id / ((size_t)kNx * kNz));
        nMinX = std::min(nMinX, x); nMaxX = std::max(nMaxX, x);
        nMinY = std::min(nMinY, y); nMaxY = std::max(nMaxY, y);
        nMinZ = std::min(nMinZ, z); nMaxZ = std::max(nMaxZ, z);
        ++wet;
        vol += w * cellVol;
    }
    if (nMaxX >= nMinX) {
        active_ = true;
        minX_ = nMinX; maxX_ = nMaxX;
        minY_ = nMinY; maxY_ = nMaxY;
        minZ_ = nMinZ; maxZ_ = nMaxZ;
        stats_.activeCells = wet;
        stats_.totalVolumeM3 = vol;
    }
    return true;
}

void VoxelFluid::appendRenderMesh(std::vector<WaterSimVertex>& outVerts, std::vector<uint32_t>& outIdx) const {
    if (!active_ || maxX_ < minX_) return;

    // Zero-squares ocean-grade contour meshing:
    // 1. Where water meets curved TERRAIN (craters, beaches, slopes), extend the water surface
    //    horizontally 2 cells INTO the terrain at the exact pool surface height so the GPU Z-buffer
    //    + PSMainDyn shoreline feathering slice a 100% mathematically smooth curved shoreline
    //    (identical to the real ocean — zero 0.5m grid squares!).
    // 2. Where water meets vertical VOXEL WALLS (pools/tanks/rooms), stay flush without poking
    //    through thin 0.25m walls.
    // 3. Where water meets open dry air on flat ground, dip a 2-cell dry skirt cleanly beneath
    //    real terrain floorY_ with 4-pass Gaussian smoothing.
    const int xStart = std::max(1, minX_ - 2);
    const int xEnd   = std::min(kNx - 2, maxX_ + 2);
    const int zStart = std::max(1, minZ_ - 2);
    const int zEnd   = std::min(kNz - 2, maxZ_ + 2);
    const int gw = xEnd - xStart + 1;
    const int gh = zEnd - zStart + 1;
    const int vw = gw + 1;
    const int vh = gh + 1;
    if (gw <= 0 || gh <= 0) return;

    std::vector<uint8_t> wetCell((size_t)gw * gh);
    std::vector<uint8_t> emitCell((size_t)gw * gh);
    std::vector<uint8_t> terrCell((size_t)gw * gh);
    std::vector<float>   cellSurfY((size_t)gw * gh);
    std::vector<float>   cellDepth((size_t)gw * gh);
    std::vector<float>   cellSpeed((size_t)gw * gh);
    std::vector<float>   extSurfY((size_t)gw * gh);
    std::vector<int32_t> vIdx((size_t)vw * vh);
    std::vector<float>   vY((size_t)vw * vh);
    std::vector<float>   vY2((size_t)vw * vh);
    std::vector<float>   vD((size_t)vw * vh);
    std::vector<float>   vF((size_t)vw * vh);
    std::vector<uint8_t> vPin((size_t)vw * vh);
    std::vector<float>   vOffX((size_t)vw * vh);
    std::vector<float>   vOffZ((size_t)vw * vh);

    auto sampleFloor = [&](int gx, int gz) -> float {
        int x = std::clamp(xStart + gx, 0, kNx - 1);
        int z = std::clamp(zStart + gz, 0, kNz - 1);
        return floorY_[(size_t)z * kNx + x];
    };

    for (int y = minY_; y <= maxY_; ++y) {
        const float baseY = originY_ + y * kCellM;
        const float cellMidY = baseY + 0.5f * kCellM;
        std::fill(wetCell.begin(), wetCell.end(), 0);
        std::fill(emitCell.begin(), emitCell.end(), 0);
        std::fill(terrCell.begin(), terrCell.end(), 0);
        std::fill(extSurfY.begin(), extSurfY.end(), 0.0f);
        int layerWet = 0;

        for (int gz = 0; gz < gh; ++gz) {
            int z = zStart + gz;
            for (int gx = 0; gx < gw; ++gx) {
                int x = xStart + gx;
                size_t gi = (size_t)gz * gw + gx;
                // Identify cells that are solid purely because they are inside terrain (crater wall/slope)
                if (cellMidY < sampleFloor(gx, gz) + 0.12f) {
                    terrCell[gi] = 1;
                }
                size_t id = idx(x, y, z);
                float w = water_[id];
                if (w < 0.015f) continue;
                if (y + 1 < kNy && water_[idx(x, y + 1, z)] > 0.05f) continue;

                float colDepth = std::min(1.0f, w) * kCellM;
                for (int by = y - 1; by >= 0; --by) {
                    float bw = water_[idx(x, by, z)];
                    if (bw < 0.05f) break;
                    colDepth += std::min(1.0f, bw) * kCellM;
                }
                wetCell[gi] = 1;
                float surf = baseY + std::min(1.0f, w) * kCellM;
                if (y > 0 && solid_[idx(x, y - 1, z)] == 1) surf -= 0.25f;
                cellSurfY[gi] = surf;
                cellDepth[gi] = colDepth;
                cellSpeed[gi] = speed_[id];
                extSurfY[gi] = cellSurfY[gi];
                ++layerWet;
            }
        }
        if (layerWet == 0) continue;

        // Mark wet cells + 2-cell apron:
        // - Into TERRAIN-solid crater walls/slopes: extend FLAT at nearest wet pool surface height!
        // - Into open dry air: emit dipped dry skirt!
        // - Into vertical non-terrain voxel walls (thin tank/building walls): do NOT poke through!
        for (int gz = 0; gz < gh; ++gz) {
            int z = zStart + gz;
            for (int gx = 0; gx < gw; ++gx) {
                size_t gi = (size_t)gz * gw + gx;
                if (wetCell[gi]) {
                    emitCell[gi] = 1;
                    continue;
                }
                int x = xStart + gx;
                bool isSolid = (solid_[idx(x, y, z)] != 0);
                bool isTerrain = (terrCell[gi] != 0);
                // Skip pure vertical voxel walls (buildings/tanks), but ALLOW terrain crater slopes!
                if (isSolid && !isTerrain) continue;
                // Never emit a floating mid-air dry-air apron around elevated pools/rooftops/ledges!
                if (!isTerrain && baseY > sampleFloor(gx, gz) + 0.55f) continue;

                float sumWetY = 0.0f;
                int wetCnt = 0;
                for (int dz = -2; dz <= 2; ++dz) {
                    int nz = gz + dz;
                    if (nz < 0 || nz >= gh) continue;
                    for (int dx = -2; dx <= 2; ++dx) {
                        int nx = gx + dx;
                        if (nx < 0 || nx >= gw) continue;
                        size_t ngi = (size_t)nz * gw + nx;
                        if (wetCell[ngi]) {
                            sumWetY += cellSurfY[ngi];
                            ++wetCnt;
                        }
                    }
                }
                if (wetCnt > 0) {
                    emitCell[gi] = 1;
                    if (isTerrain) {
                        // Extend horizontally into the curved crater/beach terrain at exact pool level
                        extSurfY[gi] = sumWetY / (float)wetCnt;
                    }
                }
            }
        }

        std::fill(vIdx.begin(), vIdx.end(), -1);
        std::fill(vPin.begin(), vPin.end(), 0);
        std::fill(vOffX.begin(), vOffX.end(), 0.0f);
        std::fill(vOffZ.begin(), vOffZ.end(), 0.0f);

        for (int vz = 0; vz < vh; ++vz) {
            for (int vx = 0; vx < vw; ++vx) {
                bool need = false;
                for (int dz = -1; dz <= 0 && !need; ++dz) {
                    int cz = vz + dz;
                    if (cz < 0 || cz >= gh) continue;
                    for (int dx = -1; dx <= 0; ++dx) {
                        int cx = vx + dx;
                        if (cx < 0 || cx >= gw) continue;
                        if (emitCell[(size_t)cz * gw + cx]) { need = true; break; }
                    }
                }
                if (!need) continue;

                float sumY = 0.0f, sumD = 0.0f, sumS = 0.0f;
                float sumTerrY = 0.0f;
                float minFloor = 1e9f;
                int wc = 0, terrExtC = 0, wallC = 0, halfWallC = 0;
                float wallDirX = 0.0f, wallDirZ = 0.0f;
                for (int dz = -1; dz <= 0; ++dz) {
                    int cz = vz + dz;
                    if (cz < 0 || cz >= gh) continue;
                    for (int dx = -1; dx <= 0; ++dx) {
                        int cx = vx + dx;
                        if (cx < 0 || cx >= gw) continue;
                        minFloor = std::min(minFloor, sampleFloor(cx, cz));
                        size_t gi = (size_t)cz * gw + cx;
                        if (wetCell[gi]) {
                            sumY += cellSurfY[gi];
                            sumD += cellDepth[gi];
                            sumS += cellSpeed[gi];
                            ++wc;
                        } else if (emitCell[gi] && terrCell[gi]) {
                            sumTerrY += extSurfY[gi];
                            ++terrExtC;
                        } else if (uint8_t st = solid_[idx(xStart + cx, y, zStart + cz)]) {
                            ++wallC;
                            if (st == 1) ++halfWallC;
                            wallDirX += (dx == 0) ? 1.0f : -1.0f;
                            wallDirZ += (dz == 0) ? 1.0f : -1.0f;
                        }
                    }
                }
                if (minFloor > 1e8f) minFloor = baseY;
                float dippedFloor = std::min(baseY - 0.35f, minFloor - 0.35f);

                size_t vi = (size_t)vz * vw + vx;
                vIdx[vi] = 0;
                if (wc > 0) {
                    float avgWetY = sumY / (float)wc;
                    float avgD = sumD / (float)wc;
                    // Terrain extensions & solid walls keep the water plane completely flat so
                    // the GPU Z-buffer slices a perfectly smooth organic shoreline!
                    int effFull = wc + terrExtC + wallC;
                    if (wallC > 0) {
                        // Flush against vertical voxel pool/tank walls: pin flat at water height
                        // and tuck 0.24 m into the solid wall cell so zero 1-voxel gap ever appears.
                        // Against a half-height rim (solid==1, concrete top at baseY+0.25m), clamp
                        // strictly to baseY+0.24m so water never hovers above the concrete rim.
                        float wy = (halfWallC > 0) ? std::min(avgWetY, baseY + 0.24f) : avgWetY;
                        vY[vi] = wy;
                        vD[vi] = std::max(avgD, 0.12f);
                        vPin[vi] = 1;
                        if (wallDirX != 0.0f) vOffX[vi] = (wallDirX > 0.0f ? 0.24f : -0.24f);
                        if (wallDirZ != 0.0f) vOffZ[vi] = (wallDirZ > 0.0f ? 0.24f : -0.24f);
                    } else if (effFull >= 4) {
                        vY[vi] = avgWetY;
                        vD[vi] = avgD;
                    } else if (baseY > minFloor + 0.55f) {
                        // Elevated waterfall/spill edge: crisp thin lip instead of plunging a sheet to terrain
                        vY[vi] = std::max(baseY - 0.08f, avgWetY - 0.06f);
                        vD[vi] = avgD * 0.5f;
                    } else {
                        float frac = (float)effFull * 0.25f;
                        vY[vi] = dippedFloor + (avgWetY - dippedFloor) * frac;
                        vD[vi] = avgD * frac;
                    }
                    vF[vi] = std::clamp((sumS / (float)wc) * 0.10f, 0.0f, 0.40f);
                } else if (terrExtC > 0) {
                    // Pure terrain-embedded apron vertex: stay FLAT at the pool level!
                    // Terrain rises above this height so Z-buffer clips it cleanly with zero squares!
                    vY[vi] = sumTerrY / (float)terrExtC;
                    vD[vi] = 0.05f;
                    vF[vi] = 0.0f;
                } else {
                    // Open dry-air outer skirt vertex: plunge cleanly below actual terrain height
                    vY[vi] = dippedFloor;
                    vD[vi] = 0.0f;
                    vF[vi] = 0.0f;
                    vPin[vi] = 1;
                }
            }
        }

        // 4 passes of 3x3 Gaussian smoothing on non-pinned vertices
        for (int pass = 0; pass < 4; ++pass) {
            vY2 = vY;
            for (int vz = 1; vz < vh - 1; ++vz) {
                for (int vx = 1; vx < vw - 1; ++vx) {
                    size_t vi = (size_t)vz * vw + vx;
                    if (vIdx[vi] < 0 || vPin[vi]) continue;
                    float acc = 0.0f, wsum = 0.0f;
                    static const float kw[3][3] = {{1, 2, 1}, {2, 4, 2}, {1, 2, 1}};
                    for (int dz = -1; dz <= 1; ++dz) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            size_t ni = (size_t)(vz + dz) * vw + (vx + dx);
                            if (vIdx[ni] < 0) continue;
                            float wt = kw[dz + 1][dx + 1];
                            acc += vY[ni] * wt;
                            wsum += wt;
                        }
                    }
                    if (wsum > 0.0f) vY2[vi] = acc / wsum;
                }
            }
            vY.swap(vY2);
        }

        for (int vz = 0; vz < vh; ++vz) {
            float wz = originZ_ + (zStart + vz) * kCellM;
            for (int vx = 0; vx < vw; ++vx) {
                size_t vi = (size_t)vz * vw + vx;
                if (vIdx[vi] < 0) continue;
                float wx = originX_ + (xStart + vx) * kCellM + vOffX[vi];
                float wzAdj = wz + vOffZ[vi];
                float yc = vY[vi];
                float yL = (vx > 0 && vIdx[vi - 1] >= 0) ? vY[vi - 1] : yc;
                float yR = (vx + 1 < vw && vIdx[vi + 1] >= 0) ? vY[vi + 1] : yc;
                float yD = (vz > 0 && vIdx[vi - vw] >= 0) ? vY[vi - vw] : yc;
                float yU = (vz + 1 < vh && vIdx[vi + vw] >= 0) ? vY[vi + vw] : yc;
                Vec3 n = normalize(Vec3(yL - yR, 2.0f * kCellM, yD - yU));
                vIdx[vi] = (int32_t)outVerts.size();
                outVerts.push_back({{wx, yc, wzAdj}, {n.x, n.y, n.z}, {vF[vi], vD[vi]}});
            }
        }

        for (int gz = 0; gz < gh; ++gz) {
            for (int gx = 0; gx < gw; ++gx) {
                if (!emitCell[(size_t)gz * gw + gx]) continue;
                int32_t i00 = vIdx[(size_t)gz * vw + gx];
                int32_t i10 = vIdx[(size_t)gz * vw + (gx + 1)];
                int32_t i11 = vIdx[(size_t)(gz + 1) * vw + (gx + 1)];
                int32_t i01 = vIdx[(size_t)(gz + 1) * vw + gx];
                if (i00 < 0 || i10 < 0 || i11 < 0 || i01 < 0) continue;
                outIdx.push_back((uint32_t)i00);
                outIdx.push_back((uint32_t)i10);
                outIdx.push_back((uint32_t)i11);
                outIdx.push_back((uint32_t)i00);
                outIdx.push_back((uint32_t)i11);
                outIdx.push_back((uint32_t)i01);
            }
        }
    }
}

}  // namespace ag
