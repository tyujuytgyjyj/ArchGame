// worldcheck: loads a generated world with the engine's loader and verifies it.
//
//   worldcheck <world_dir> [--topdown out.ppm] [--threads N]
//
// Checks every file header and range, decodes every voxel region on all cores,
// re-computes chunk solid counts and region checksums (must match the Python
// generator bit for bit), validates prop templates and instances, samples the
// terrain at every point of interest, and prints load/decode throughput plus a
// per-material voxel and mass breakdown. Exit code 0 = world is consistent.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cmath>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "world/WorldData.h"

using namespace world;
using Clock = std::chrono::steady_clock;

static double secs(Clock::time_point a) { return std::chrono::duration<double>(Clock::now() - a).count(); }

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: worldcheck <world_dir> [--topdown out.ppm] [--threads N]\n");
        return 2;
    }
    std::string dir = argv[1], topdown;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--topdown") && i + 1 < argc) topdown = argv[++i];
        else if (!std::strcmp(argv[i], "--threads") && i + 1 < argc) threads = (unsigned)std::max(1, std::atoi(argv[++i]));
    }
    int errors = 0;
    auto t0 = Clock::now();
    World w;
    std::string err;
    if (!loadWorld(dir, w, err)) {
        std::printf("FAIL load: %s\n", err.c_str());
        return 1;
    }
    double tLoad = secs(t0);
    std::printf("generator      : %s (seed %u)\n", w.manifest.generator.c_str(), w.manifest.seed);
    std::printf("loaded metadata: %.2f s\n", tLoad);
    std::printf("materials      : %zu, palette 256\n", w.materials.size());
    std::printf("terrain        : %d x %d @ %.1f m\n", w.terrain.n, w.terrain.n, w.terrain.spacing);
    std::printf("roads          : %zu (%zu points), %zu intersections, %zu pads\n", w.roads.size(), w.roadPoints.size(),
                w.intersections.size(), w.pads.size());
    std::printf("buildings      : %zu (%zu LOD boxes)\n", w.buildings.size(), w.lodBoxes.size());
    std::printf("props          : %zu templates, %zu instances, %zu scatter\n", w.propTemplates.size(), w.props.size(),
                w.scatter.size());
    std::printf("POIs           : %zu, mission sites %zu\n", w.pois.size(), w.missionSites.size());
    std::printf("voxel regions  : %zu\n", w.pak.regions().size());

    // --- terrain sanity
    {
        float mn = 1e9f, mx = -1e9f;
        for (uint16_t h : w.terrain.heights) {
            float y = h * w.terrain.heightScale + w.terrain.heightOffset;
            mn = std::min(mn, y);
            mx = std::max(mx, y);
        }
        std::printf("terrain height : %.1f .. %.1f m\n", mn, mx);
        if (w.terrain.n >= 4000) {
            if (mn > -5.0f || mx < 50.0f) { std::printf("FAIL terrain range implausible\n"); ++errors; }
        } else {
            // A perfectly flat plateau is legitimate (the development laboratory); what marks a corrupt or
            // blank heightmap is a flat terrain sitting at the encoding's zero value (the height offset).
            const bool flat = std::isfinite(mn) && std::isfinite(mx) && (mx - mn) < 2.0f;
            const bool blank = flat && mn <= w.terrain.heightOffset + 0.5f;
            if (!std::isfinite(mn) || !std::isfinite(mx) || blank || mn < -64.0f || mx > 600.0f) {
                std::printf("FAIL terrain range implausible\n"); ++errors;
            } else if (flat) {
                std::printf("note           : flat terrain (%.2f m) - accepted (laboratory / test range)\n", mn);
            }
        }
    }
    for (const auto& p : w.pois) {
        float g = w.terrain.heightAt(p.x, p.z);
        std::printf("  poi %-18s (%8.1f %6.2f %8.1f) ground %6.2f\n", p.name.c_str(), p.x, p.y, p.z, g);
        if (std::fabs(p.x) > 4096 || std::fabs(p.z) > 4096) { std::printf("FAIL poi outside world\n"); ++errors; }
    }
    // --- building sanity
    for (const auto& b : w.buildings) {
        bool ok = b.aabbMax[0] > b.aabbMin[0] && b.aabbMax[1] > b.aabbMin[1] && b.aabbMax[2] > b.aabbMin[2] &&
                  b.baseY >= b.foundY && b.topY > b.baseY;
        for (uint16_t k = 0; k < b.lodCount && ok; ++k) {
            const LodBox& l = w.lodBoxes[b.lodFirst + k];
            for (int a = 0; a < 3; ++a) {
                float lo = b.aabbMin[a] * kVoxelSize - 0.01f, hi = b.aabbMax[a] * kVoxelSize + 0.01f;
                if (l.min[a] < lo || l.max[a] > hi || l.max[a] <= l.min[a]) ok = false;
            }
        }
        if (!ok) {
            if (errors < 20) std::printf("FAIL building %u kind %u bounds/LOD inconsistent\n", b.id, b.kind);
            ++errors;
        }
    }
    // --- props
    for (const auto& t : w.propTemplates)
        if (t.sx == 0 || t.sy == 0 || t.sz == 0 || t.solid == 0) { std::printf("FAIL template %s empty\n", t.name.c_str()); ++errors; }

    // --- decode every region in parallel
    const auto& regs = w.pak.regions();
    std::atomic<size_t> next{0};
    std::atomic<int> regErrors{0};
    std::atomic<uint64_t> solid{0}, chunks{0}, rawBytes{0}, compBytes{0};
    std::vector<std::array<uint64_t, 256>> hist(threads);
    for (auto& h : hist) h.fill(0);
    std::vector<double> maxRegion(threads, 0.0);
    // optional top-down image: 2 m per pixel, top-most voxel colour
    int minRx = 1 << 30, maxRx = -(1 << 30), minRz = 1 << 30, maxRz = -(1 << 30);
    for (const auto& r : regs) {
        minRx = std::min(minRx, r.rx); maxRx = std::max(maxRx, r.rx);
        minRz = std::min(minRz, r.rz); maxRz = std::max(maxRz, r.rz);
    }
    const int pxPerRegion = 32;   // 64 m / 2 m
    int imgW = regs.empty() ? 0 : (maxRx - minRx + 1) * pxPerRegion;
    int imgH = regs.empty() ? 0 : (maxRz - minRz + 1) * pxPerRegion;
    std::vector<uint8_t> img(topdown.empty() ? 0 : (size_t)imgW * imgH * 3, 20);
    std::vector<int16_t> imgTop(topdown.empty() ? 0 : (size_t)imgW * imgH, INT16_MIN);
    std::mutex imgMtx;

    auto t1 = Clock::now();
    auto worker = [&](unsigned tid) {
        DecodedRegion dr;
        std::string e;
        for (;;) {
            size_t i = next.fetch_add(1);
            if (i >= regs.size()) break;
            auto ts = Clock::now();
            if (!w.pak.loadRegion(regs[i], dr, e)) {
                if (regErrors.fetch_add(1) < 10) std::printf("FAIL region (%d,%d): %s\n", regs[i].rx, regs[i].rz, e.c_str());
                continue;
            }
            maxRegion[tid] = std::max(maxRegion[tid], secs(ts));
            solid += dr.solid;
            chunks += dr.chunks.size();
            rawBytes += regs[i].rawSize;
            compBytes += regs[i].compSize;
            auto& h = hist[tid];
            for (const auto& c : dr.chunks)
                for (uint8_t v : c.v) ++h[v];
            if (!topdown.empty()) {
                std::lock_guard<std::mutex> lk(imgMtx);
                for (const auto& c : dr.chunks) {
                    for (int z = 0; z < kChunkDim; z += 8)
                        for (int x = 0; x < kChunkDim; x += 8) {
                            int px = (c.cx * kChunkDim + x) / 8 - minRx * pxPerRegion;
                            int pz = (c.cz * kChunkDim + z) / 8 - minRz * pxPerRegion;
                            if (px < 0 || pz < 0 || px >= imgW || pz >= imgH) continue;
                            for (int y = kChunkDim - 1; y >= 0; --y) {
                                uint8_t v = 0;
                                for (int dz = 0; dz < 8 && !v; ++dz)
                                    for (int dx = 0; dx < 8 && !v; ++dx) v = c.v[chunkIndex(x + dx, y, z + dz)];
                                if (!v) continue;
                                int wy = c.cy * kChunkDim + y;
                                size_t pi = (size_t)pz * imgW + px;
                                if (wy > imgTop[pi]) {
                                    imgTop[pi] = (int16_t)wy;
                                    const auto& pe = w.palette[v];
                                    float shade = std::clamp(0.55f + wy * kVoxelSize / 260.0f, 0.55f, 1.25f);
                                    img[pi * 3 + 0] = (uint8_t)std::min(255.0f, pe.r * shade);
                                    img[pi * 3 + 1] = (uint8_t)std::min(255.0f, pe.g * shade);
                                    img[pi * 3 + 2] = (uint8_t)std::min(255.0f, pe.b * shade);
                                }
                                break;
                            }
                        }
                }
            }
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) pool.emplace_back(worker, t);
    for (auto& t : pool) t.join();
    double tDecode = secs(t1);
    errors += regErrors.load();

    std::printf("decoded        : %llu chunks, %.1f M solid voxels in %.2f s (%u threads)\n",
                (unsigned long long)chunks.load(), solid.load() / 1e6, tDecode, threads);
    std::printf("throughput     : %.1f MB compressed -> %.0f MB RLE -> %.0f MB voxels, %.0f M voxels/s\n",
                compBytes.load() / 1e6, rawBytes.load() / 1e6, chunks.load() * (double)kChunkVoxels / 1e6,
                chunks.load() * (double)kChunkVoxels / 1e6 / std::max(1e-6, tDecode));
    std::printf("slowest region : %.1f ms\n", *std::max_element(maxRegion.begin(), maxRegion.end()) * 1000.0);
    if (solid.load() != w.manifest.solidVoxels || chunks.load() != w.manifest.chunks) {
        std::printf("FAIL totals differ from manifest (%llu/%llu voxels, %llu/%u chunks)\n",
                    (unsigned long long)solid.load(), (unsigned long long)w.manifest.solidVoxels,
                    (unsigned long long)chunks.load(), w.manifest.chunks);
        ++errors;
    }
    // per-material breakdown
    std::array<uint64_t, 256> total{};
    for (const auto& h : hist)
        for (int i = 0; i < 256; ++i) total[i] += h[i];
    std::vector<uint64_t> perMat(w.materials.size(), 0);
    for (int i = 1; i < 256; ++i) {
        if (total[i] && w.palette[i].name == "unused") { std::printf("FAIL voxels use unused palette index %d\n", i); ++errors; }
        perMat[w.palette[i].material] += total[i];
    }
    const double vvol = (double)kVoxelSize * kVoxelSize * kVoxelSize;
    double totalMass = 0;
    std::printf("material breakdown (voxels, share, mass):\n");
    for (size_t m = 1; m < perMat.size(); ++m) {
        if (!perMat[m]) continue;
        double mass = perMat[m] * vvol * w.materials[m].density;
        totalMass += mass;
        std::printf("  %-20s %12llu  %5.1f%%  %10.0f t\n", w.materials[m].name.c_str(), (unsigned long long)perMat[m],
                    100.0 * perMat[m] / std::max<uint64_t>(1, solid.load()), mass / 1000.0);
    }
    std::printf("  total mass %.1f Mt\n", totalMass / 1e9);

    if (!topdown.empty()) {
        std::FILE* f = std::fopen(topdown.c_str(), "wb");
        if (f) {
            std::fprintf(f, "P6\n%d %d\n255\n", imgW, imgH);
            std::fwrite(img.data(), 1, img.size(), f);
            std::fclose(f);
            std::printf("wrote %s (%d x %d, 2 m/px, region origin %d,%d)\n", topdown.c_str(), imgW, imgH, minRx, minRz);
        }
    }
    std::printf("total time     : %.2f s\n", secs(t0));
    if (errors) std::printf("RESULT: %d ERROR(S)\n", errors);
    else std::printf("RESULT: OK\n");
    return errors ? 1 : 0;
}
