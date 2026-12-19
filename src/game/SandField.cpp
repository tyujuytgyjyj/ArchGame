#include "game/SandField.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/Log.h"
#include "miniz.h"
#include "world/WorldData.h"

namespace ag {

namespace fs = std::filesystem;


static float smooth01(float a, float b, float x) {
    float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3 - 2 * t);
}

SandField::~SandField() { saveAll(); }

void SandField::init(const std::string& saveDir, const world::Terrain* terrain) {
    dir_ = saveDir;
    terrain_ = terrain;
    tiles_.clear();
    disk_.clear();
    fineCount_ = 0;
    savedBytes_ = 0;
    std::error_code ec;
    if (fs::exists(dir_, ec)) {
        for (const auto& e : fs::directory_iterator(dir_, ec)) {
            int tx, tz;
            std::string n = e.path().filename().string();
            if (std::sscanf(n.c_str(), "t_%d_%d.sand", &tx, &tz) == 2) {
                disk_.insert(key(tx, tz));
                savedBytes_ += (uint64_t)e.file_size(ec);
            }
        }
    }
    logf("sand: %zu saved tiles (%.1f MB) in %s", disk_.size(), savedBytes_ / 1048576.0, dir_.c_str());
}

std::string SandField::path(int tx, int tz) const {
    char b[64];
    std::snprintf(b, sizeof(b), "/t_%d_%d.sand", tx, tz);
    return dir_ + b;
}

// ------------------------------------------------------------- persistence --

bool SandField::loadTile(Tile& t, bool fineToo) {
    std::ifstream f(path(t.tx, t.tz), std::ios::binary);
    if (!f) return false;
    char magic[4];
    uint32_t ver = 0;
    int32_t tx = 0, tz = 0;
    f.read(magic, 4);
    f.read((char*)&ver, 4);
    f.read((char*)&tx, 4);
    f.read((char*)&tz, 4);
    if (!f || std::memcmp(magic, "AGSD", 4) != 0 || ver != 1 || tx != t.tx || tz != t.tz) {
        logf("sand: ignoring damaged tile file %s", path(t.tx, t.tz).c_str());
        return false;
    }
    t.coarse.resize((size_t)kCoarse * kCoarse);
    f.read((char*)t.coarse.data(), (std::streamsize)(t.coarse.size() * 2));
    if (!fineToo) return (bool)f;
    uint32_t clen = 0;
    f.read((char*)&clen, 4);
    std::vector<uint8_t> comp(clen);
    f.read((char*)comp.data(), clen);
    if (!f) return false;
    std::vector<int16_t> h((size_t)kRes * kRes);
    mz_ulong outLen = (mz_ulong)(h.size() * 2);
    if (mz_uncompress((unsigned char*)h.data(), &outLen, comp.data(), clen) != MZ_OK || outLen != h.size() * 2) {
        logf("sand: could not decompress %s", path(t.tx, t.tz).c_str());
        return false;
    }
    if (t.h.empty()) ++fineCount_;
    t.h.swap(h);
    t.gpuDirty = true;
    t.dx0 = t.dz0 = 0;
    t.dx1 = t.dz1 = kRes;
    ++t.version;
    ++globalVersion_;
    return true;
}

void SandField::saveTile(Tile& t) {
    if (!t.saveDirty || t.h.empty()) return;
    std::error_code ec;
    fs::create_directories(dir_, ec);
    mz_ulong bound = mz_compressBound((mz_ulong)(t.h.size() * 2));
    std::vector<uint8_t> comp(bound);
    mz_ulong clen = bound;
    if (mz_compress2(comp.data(), &clen, (const unsigned char*)t.h.data(), (mz_ulong)(t.h.size() * 2), 6) != MZ_OK) {
        logf("sand: compression failed for tile %d,%d", t.tx, t.tz);
        return;
    }
    std::string p = path(t.tx, t.tz), tmp = p + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) { logf("sand: cannot write %s", tmp.c_str()); return; }
        uint32_t ver = 1, cl = (uint32_t)clen;
        int32_t tx = t.tx, tz = t.tz;
        f.write("AGSD", 4);
        f.write((const char*)&ver, 4);
        f.write((const char*)&tx, 4);
        f.write((const char*)&tz, 4);
        f.write((const char*)t.coarse.data(), (std::streamsize)(t.coarse.size() * 2));
        f.write((const char*)&cl, 4);
        f.write((const char*)comp.data(), clen);
        if (!f) { logf("sand: write failed %s", tmp.c_str()); return; }
    }
    uint64_t old = 0;
    if (fs::exists(p, ec)) old = (uint64_t)fs::file_size(p, ec);
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(p, ec); fs::rename(tmp, p, ec); }
    savedBytes_ = savedBytes_ - std::min(savedBytes_, old) + 32 + t.coarse.size() * 2 + clen;
    disk_.insert(key(t.tx, t.tz));
    t.saveDirty = false;
}

void SandField::saveAll() {
    int n = 0;
    for (auto& kv : tiles_)
        if (kv.second.saveDirty) { saveTile(kv.second); ++n; }
    if (n) logf("sand: saved %d tiles", n);
}

void SandField::clearAll() {
    std::error_code ec;
    for (uint64_t k : disk_) fs::remove(path((int)(int32_t)(k >> 32), (int)(int32_t)(k & 0xFFFFFFFFu)), ec);
    disk_.clear();
    for (auto& kv : tiles_) {
        Tile& t = kv.second;
        if (!t.h.empty()) std::fill(t.h.begin(), t.h.end(), (int16_t)0);
        std::fill(t.coarse.begin(), t.coarse.end(), (int16_t)0);
        t.saveDirty = false;
        markDirty(t, 0, 0, kRes, kRes);
    }
    savedBytes_ = 0;
}

// ------------------------------------------------------------------ tiles --

SandField::Tile* SandField::find(int tx, int tz) {
    auto it = tiles_.find(key(tx, tz));
    return it == tiles_.end() ? nullptr : &it->second;
}

const SandField::Tile* SandField::findCoarse(int tx, int tz) const {
    auto it = tiles_.find(key(tx, tz));
    if (it != tiles_.end()) return &it->second;
    if (!onDisk(tx, tz)) return nullptr;
    // load the summary lazily (cheap: header only)
    SandField* self = const_cast<SandField*>(this);
    Tile t;
    t.tx = tx;
    t.tz = tz;
    if (!self->loadTile(t, false)) return nullptr;
    t.lastUse = now_;
    auto res = self->tiles_.emplace(key(tx, tz), std::move(t));
    return &res.first->second;
}

SandField::Tile* SandField::fineTile(int tx, int tz) {
    Tile* t = find(tx, tz);
    if (t && t->fine()) { t->lastUse = now_; return t; }
    if (!onDisk(tx, tz)) return nullptr;
    if (!t) {
        Tile nt;
        nt.tx = tx;
        nt.tz = tz;
        t = &tiles_.emplace(key(tx, tz), std::move(nt)).first->second;
    }
    if (!loadTile(*t, true)) return nullptr;
    t->lastUse = now_;
    return t;
}

SandField::Tile& SandField::touch(int tx, int tz) {
    Tile* t = fineTile(tx, tz);
    if (t) return *t;
    Tile& n = tiles_[key(tx, tz)];
    n.tx = tx;
    n.tz = tz;
    if (n.h.empty()) {
        n.h.assign((size_t)kRes * kRes, 0);
        ++fineCount_;
    }
    if (n.coarse.empty()) n.coarse.assign((size_t)kCoarse * kCoarse, 0);
    n.lastUse = now_;
    return n;
}

void SandField::evict() {
    if (fineCount_ <= budget_) return;
    std::vector<std::pair<double, uint64_t>> lru;
    for (auto& kv : tiles_)
        if (kv.second.fine()) lru.push_back({kv.second.lastUse, kv.first});
    std::sort(lru.begin(), lru.end());
    for (auto& e : lru) {
        if (fineCount_ <= budget_) break;
        Tile& t = tiles_[e.second];
        // never drop what is right next to the focus
        float cx = (t.tx + 0.5f) * kTile, cz = (t.tz + 0.5f) * kTile;
        if (std::fabs(cx - focus_.x) < 40 && std::fabs(cz - focus_.z) < 40) continue;
        saveTile(t);
        if (t.saveDirty) continue;   // could not save: keep it
        std::vector<int16_t>().swap(t.h);
        --fineCount_;
    }
}

void SandField::markDirty(Tile& t, int x0, int z0, int x1, int z1) {
    if (!t.gpuDirty) { t.dx0 = x0; t.dz0 = z0; t.dx1 = x1; t.dz1 = z1; }
    else {
        t.dx0 = std::min(t.dx0, x0); t.dz0 = std::min(t.dz0, z0);
        t.dx1 = std::max(t.dx1, x1); t.dz1 = std::max(t.dz1, z1);
    }
    t.gpuDirty = true;
    t.saveDirty = true;
    ++t.version;
    ++globalVersion_;
    updateCoarse(t, x0, z0, x1, z1);
}

void SandField::updateCoarse(Tile& t, int x0, int z0, int x1, int z1) {
    if (t.h.empty()) return;
    if (t.coarse.empty()) t.coarse.assign((size_t)kCoarse * kCoarse, 0);
    const int f = kRes / kCoarse;
    for (int cz = z0 / f; cz <= std::min(kCoarse - 1, (z1 - 1) / f); ++cz)
        for (int cx = x0 / f; cx <= std::min(kCoarse - 1, (x1 - 1) / f); ++cx) {
            int sum = 0;
            for (int z = 0; z < f; ++z)
                for (int x = 0; x < f; ++x) sum += t.h[(size_t)(cz * f + z) * kRes + cx * f + x];
            t.coarse[(size_t)cz * kCoarse + cx] = (int16_t)(sum / (f * f));
        }
}

int16_t* SandField::sampleRef(int ix, int iz, bool create) {
    int tx = floorDiv(ix, kRes), tz = floorDiv(iz, kRes);
    Tile* t = create ? &touch(tx, tz) : fineTile(tx, tz);
    if (!t) return nullptr;
    return &t->h[(size_t)(iz - tz * kRes) * kRes + (ix - tx * kRes)];
}

float SandField::sampleM(int ix, int iz) {
    int16_t* p = sampleRef(ix, iz, false);
    return p ? *p * kUnit : 0.0f;
}

float SandField::offset(float x, float z) {
    float gx = x / kTexel - 0.5f, gz = z / kTexel - 0.5f;
    int ix = (int)std::floor(gx), iz = (int)std::floor(gz);
    float fx = gx - ix, fz = gz - iz;
    float a = sampleM(ix, iz), b = sampleM(ix + 1, iz), c = sampleM(ix, iz + 1), d = sampleM(ix + 1, iz + 1);
    return (a * (1 - fx) + b * fx) * (1 - fz) + (c * (1 - fx) + d * fx) * fz;
}

float SandField::sandiness(float x, float z) const {
    if (!terrain_ || terrain_->n < 2) return 0;
    const world::Terrain& T = *terrain_;
    float gx = (x - T.originX) / T.spacing, gz = (z - T.originZ) / T.spacing;
    int ix = (int)std::floor(gx), iz = (int)std::floor(gz);
    float fx = gx - ix, fz = gz - iz;
    auto ind = [&](int sx, int sz) {
        sx = std::clamp(sx, 0, T.n - 1);
        sz = std::clamp(sz, 0, T.n - 1);
        uint8_t s = T.surface[(size_t)sz * T.n + sx];
        return (s == world::SURF_SAND || s == world::SURF_SEABED) ? 1.0f : (s == world::SURF_DIRT || s == world::SURF_SCRUB ? 0.35f : 0.0f);
    };
    float v = (ind(ix, iz) * (1 - fx) + ind(ix + 1, iz) * fx) * (1 - fz) + (ind(ix, iz + 1) * (1 - fx) + ind(ix + 1, iz + 1) * fx) * fz;
    return smooth01(0.15f, 0.85f, v);
}

float SandField::wetness(float y) const {
    float sea = terrain_ ? terrain_->seaLevel : 0.0f;
    return 1.0f - smooth01(sea + 0.25f, sea + 1.1f, y);
}

// ------------------------------------------------------------------ stamps --

// Gathers the box (plus a margin for rims and slumping) into a float grid, lets the profile
// press the sand down relative to the undisturbed surroundings, pushes the displaced volume
// into the rim, relaxes over-steep walls, and writes everything back.
void SandField::apply(const Box& b, float rimWidth, float rimFraction, float firmness,
                      float (*depth)(const void* ctx, float x, float z, float& rim), const void* ctx) {
    const float margin = rimWidth + 0.15f;
    int ix0 = (int)std::floor((b.x0 - margin) / kTexel), ix1 = (int)std::ceil((b.x1 + margin) / kTexel);
    int iz0 = (int)std::floor((b.z0 - margin) / kTexel), iz1 = (int)std::ceil((b.z1 + margin) / kTexel);
    const int W = ix1 - ix0, H = iz1 - iz0;
    if (W <= 2 || H <= 2 || W > 4000 || H > 4000) return;
    std::vector<float> g((size_t)W * H), want((size_t)W * H, 0.0f), rim((size_t)W * H, 0.0f), sandy((size_t)W * H);
    for (int z = 0; z < H; ++z)
        for (int x = 0; x < W; ++x) {
            float wx = (ix0 + x + 0.5f) * kTexel, wz = (iz0 + z + 0.5f) * kTexel;
            size_t i = (size_t)z * W + x;
            g[i] = sampleM(ix0 + x, iz0 + z);
            sandy[i] = sandiness(wx, wz);
            float r = 0;
            want[i] = depth(ctx, wx, wz, r) * sandy[i];
            rim[i] = r * sandy[i];
        }
    // reference level = the undisturbed surface around the stamp (mean over the rim ring)
    double refSum = 0, refW = 0;
    for (size_t i = 0; i < g.size(); ++i)
        if (rim[i] > 0) { refSum += g[i] * rim[i]; refW += rim[i]; }
    float ref = refW > 0 ? (float)(refSum / refW) : 0.0f;
    double removed = 0;
    bool any = false;
    for (size_t i = 0; i < g.size(); ++i) {
        if (want[i] <= 0) continue;
        float target = ref - want[i] * firmness;
        if (target < g[i]) { removed += g[i] - target; g[i] = target; any = true; }
    }
    if (!any) return;
    // displaced volume -> rim (the rest is compaction)
    double rimTotal = 0;
    for (size_t i = 0; i < g.size(); ++i) rimTotal += rim[i];
    if (rimTotal > 0) {
        float k = (float)(removed * rimFraction / rimTotal);
        for (size_t i = 0; i < g.size(); ++i)
            if (rim[i] > 0) g[i] += rim[i] * k;
    }
    // slump: walls steeper than the angle of repose relax (wet sand holds steeper walls)
    float sea = terrain_ ? terrain_->seaLevel : 0.0f;
    float ty = terrain_ ? terrain_->heightAt((b.x0 + b.x1) * 0.5f, (b.z0 + b.z1) * 0.5f) : sea + 2;
    float wet = wetness(ty);
    float smax = kTexel * (0.65f + 1.1f * wet);
    for (int it = 0; it < 400; ++it) {
        float worst = 0;
        for (int z = 1; z < H - 1; ++z)
            for (int x = 1; x < W - 1; ++x) {
                size_t i = (size_t)z * W + x;
                const size_t nb[2] = {i + 1, i + (size_t)W};
                for (size_t j : nb) {
                    if ((j % W) == 0 || j / W >= (size_t)H - 1) continue;
                    float d = g[i] - g[j];
                    float ex = std::fabs(d) - smax;
                    if (ex <= 0) continue;
                    worst = std::max(worst, ex);
                    float m = ex * 0.45f * (d > 0 ? 1.0f : -1.0f);
                    g[i] -= m;
                    g[j] += m;
                }
            }
        if (worst < 0.0004f) break;   // walls are at the angle of repose
    }
    // write back, track the touched rectangle per tile
    struct Rect { int x0, z0, x1, z1; };
    std::unordered_map<uint64_t, Rect> touched;
    for (int z = 0; z < H; ++z)
        for (int x = 0; x < W; ++x) {
            int gx = ix0 + x, gz = iz0 + z;
            size_t i = (size_t)z * W + x;
            int16_t nv = (int16_t)std::clamp((int)std::lround(g[i] / kUnit), -32000, 32000);
            int16_t* p = sampleRef(gx, gz, nv != 0);
            if (!p || *p == nv) continue;
            *p = nv;
            int tx = floorDiv(gx, kRes), tz = floorDiv(gz, kRes);
            int lx = gx - tx * kRes, lz = gz - tz * kRes;
            auto it = touched.find(key(tx, tz));
            if (it == touched.end()) touched[key(tx, tz)] = {lx, lz, lx + 1, lz + 1};
            else {
                Rect& r = it->second;
                r.x0 = std::min(r.x0, lx); r.z0 = std::min(r.z0, lz);
                r.x1 = std::max(r.x1, lx + 1); r.z1 = std::max(r.z1, lz + 1);
            }
        }
    for (auto& kv : touched) {
        Tile* t = find((int)(int32_t)(kv.first >> 32), (int)(int32_t)(kv.first & 0xFFFFFFFFu));
        if (t) markDirty(*t, kv.second.x0, kv.second.z0, kv.second.x1, kv.second.z1);
    }
    ++stamps_;
}

namespace {
struct FootCtx { float x, z, fx, fz, rx, rz, depth, heel, toe, rimW, kickBack; bool left; };
float footDepth(const void* c, float x, float z, float& rim) {
    const FootCtx& f = *(const FootCtx*)c;
    float px = x - f.x, pz = z - f.z;
    float u = px * f.fx + pz * f.fz;                 // along the foot (toe +)
    float v = (px * f.rx + pz * f.rz) * (f.left ? -1.0f : 1.0f);   // towards the outside of the foot
    // heel ellipse and forefoot ellipse (forefoot slightly towards the big toe side)
    float hu = (u + 0.075f) / 0.052f, hv = v / 0.040f;
    float tu = (u - 0.052f) / 0.078f, tv = (v + 0.006f) / 0.050f;
    float dh = hu * hu + hv * hv, dt = tu * tu + tv * tv;
    float d = std::min(dh, dt);
    rim = 0;
    if (d < 1.0f) {
        float prof = std::pow(1.0f - d, 0.35f);
        float w = dh < dt ? f.heel : f.toe;
        return f.depth * prof * w;
    }
    // rim: distance outside the nearest ellipse (approximate, in metres)
    float out = (std::sqrt(d) - 1.0f) * (dh < dt ? 0.045f : 0.06f);
    if (out < f.rimW) {
        float r = 1.0f - out / f.rimW;
        rim = r * r * (1.0f + f.kickBack * std::max(0.0f, -u) * 8.0f);
    }
    return 0;
}
struct TireCtx { float x0, z0, dx, dz, len, w, depth, berm, tread, slipOut; };
float tireDepth(const void* c, float x, float z, float& rim) {
    const TireCtx& t = *(const TireCtx*)c;
    float px = x - t.x0, pz = z - t.z0;
    float u = px * t.dx + pz * t.dz;
    float v = -px * t.dz + pz * t.dx;
    rim = 0;
    float ext = t.w * 0.5f;
    if (u < -ext * 0.3f || u > t.len + ext * 0.3f) return 0;
    float av = std::fabs(v);
    if (av < ext) {
        // rounded rut shoulders + tread chevrons anchored to world space (continuous across segments)
        float e = av / ext;
        float prof = 1.0f - std::pow(e, 6.0f);
        float s = x * t.dx + z * t.dz + av * 0.55f;
        float tri = std::fabs(s / 0.05f - std::floor(s / 0.05f) - 0.5f) * 2.0f;
        float tread = 1.0f - t.tread * 0.28f * (tri * tri * (3 - 2 * tri));
        float endTaper = std::clamp(std::min(u + ext * 0.3f, t.len + ext * 0.3f - u) / (ext * 0.3f + 1e-3f), 0.0f, 1.0f);
        return t.depth * prof * tread * endTaper;
    }
    float out = av - ext;
    if (out < t.berm) {
        float r = 1.0f - out / t.berm;
        float side = v > 0 ? 1.0f + t.slipOut : 1.0f - t.slipOut * 0.6f;
        rim = r * r * side;
    }
    return 0;
}
struct CraterCtx { float x, z, r, d; };
float craterDepth(const void* c, float x, float z, float& rim) {
    const CraterCtx& k = *(const CraterCtx*)c;
    float q = std::hypot(x - k.x, z - k.z) / k.r;
    rim = 0;
    if (q < 1) return k.d * (1 - q * q);
    if (q < 1.7f) { float r = 1 - (q - 1) / 0.7f; rim = r * r; }
    return 0;
}
}  // namespace

void SandField::footprint(float x, float z, float dx, float dz, bool left, float massKg, float speed, float landing) {
    float l = std::hypot(dx, dz);
    if (l < 1e-4f) { dx = 0; dz = 1; l = 1; }
    dx /= l;
    dz /= l;
    if (sandiness(x, z) < 0.02f) return;
    float ty = terrain_ ? terrain_->heightAt(x, z) : 2.0f;
    float wet = wetness(ty);
    FootCtx f;
    f.fx = dx; f.fz = dz;
    f.rx = -dz; f.rz = dx;   // right of the walking direction
    float side = left ? -0.095f : 0.095f;
    f.x = x + f.rx * side;
    f.z = z + f.rz * side;
    f.left = left;
    bool running = speed > 4.0f;
    f.depth = 0.028f * std::sqrt(std::max(massKg, 20.0f) / 80.0f) + std::min(0.06f, landing * 0.011f);
    f.depth *= running ? 1.25f : 1.0f;
    f.heel = running ? 0.55f : 1.0f;      // runners land on the forefoot
    f.toe = running ? 1.2f : 0.8f;
    f.rimW = running ? 0.09f : 0.06f;
    f.kickBack = running ? 1.0f : 0.15f;  // push-off throws sand behind the toe
    float firm = 1.0f - 0.62f * wet;      // wet sand is firm: shallow, sharp prints
    float rimFrac = 0.7f - 0.35f * wet;
    Box b{f.x - 0.2f, f.z - 0.2f, f.x + 0.2f, f.z + 0.2f};
    apply(b, f.rimW, rimFrac, firm, footDepth, &f);
}

void SandField::tire(float x0, float z0, float x1, float z1, float width, float loadN, float slip, float tread) {
    float dx = x1 - x0, dz = z1 - z0, len = std::hypot(dx, dz);
    if (len < 0.01f) return;
    if (sandiness(x0, z0) < 0.02f && sandiness(x1, z1) < 0.02f) return;
    float ty = terrain_ ? terrain_->heightAt(x0, z0) : 2.0f;
    float wet = wetness(ty);
    TireCtx t;
    t.x0 = x0; t.z0 = z0; t.dx = dx / len; t.dz = dz / len; t.len = len;
    t.w = std::max(0.08f, width);
    float pressure = std::pow(std::max(loadN, 100.0f) / 4000.0f, 0.6f) / (t.w / 0.25f);
    t.depth = std::clamp(0.013f * pressure * (1.8f - 1.1f * wet), 0.003f, 0.16f) * (1.0f - 0.35f * slip);
    t.berm = t.w * (0.7f + 0.6f * slip);
    t.tread = tread * (1.0f - slip);
    t.slipOut = slip;
    float pad = t.w + t.berm + 0.1f;
    Box b{std::min(x0, x1) - pad, std::min(z0, z1) - pad, std::max(x0, x1) + pad, std::max(z0, z1) + pad};
    apply(b, t.berm, 0.6f - 0.25f * wet, 1.0f, tireDepth, &t);
}

void SandField::drag(float x0, float z0, float x1, float z1, float width, float depth) {
    float dx = x1 - x0, dz = z1 - z0, len = std::hypot(dx, dz);
    if (len < 0.01f) return;
    TireCtx t;
    t.x0 = x0; t.z0 = z0; t.dx = dx / len; t.dz = dz / len; t.len = len;
    t.w = std::max(0.05f, width);
    t.depth = depth;
    t.berm = t.w * 0.5f;
    t.tread = 0;
    t.slipOut = 0;
    float pad = t.w + t.berm + 0.1f;
    Box b{std::min(x0, x1) - pad, std::min(z0, z1) - pad, std::max(x0, x1) + pad, std::max(z0, z1) + pad};
    apply(b, t.berm, 0.6f, 1.0f, tireDepth, &t);
}

void SandField::crater(float x, float z, float radius, float depth) {
    if (radius < 0.05f || sandiness(x, z) < 0.02f) return;
    radius = std::min(radius, 6.0f);
    CraterCtx k{x, z, radius, depth};
    Box b{x - radius * 1.8f, z - radius * 1.8f, x + radius * 1.8f, z + radius * 1.8f};
    apply(b, radius * 0.7f, 0.9f, 1.0f, craterDepth, &k);
}

static float erodeDepth(const void* p, float x, float z, float& rim) {
    const auto* k = (const CraterCtx*)p;
    rim = 0.0f;
    float q = std::hypot(x - k->x, z - k->z) / k->r;
    if (q >= 1.0f) return 0.0f;
    float u = 1.0f - q * q;
    return k->d * u * u;
}

void SandField::erodeAt(float x, float z, float radius, float depth) {
    if (radius < 0.05f || depth <= 1e-5f || sandiness(x, z) < 0.10f) return;
    radius = std::min(radius, 4.0f);
    CraterCtx k{x, z, radius, std::min(depth, 0.15f)};
    Box b{x - radius, z - radius, x + radius, z + radius};
    apply(b, 0.0f, 0.0f, 1.0f, erodeDepth, &k);
}

// ------------------------------------------------------------------ update --

void SandField::update(const Vec3& focus, float dt, double time, bool erosion) {
    now_ = time;
    focus_ = focus;
    // stream in saved tiles around the focus (at most two per frame)
    int loads = 0;
    int ftx = tileOf(focus.x), ftz = tileOf(focus.z);
    for (int r = 0; r <= 3 && loads < 2; ++r)
        for (int dz = -r; dz <= r && loads < 2; ++dz)
            for (int dx = -r; dx <= r && loads < 2; ++dx) {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                int tx = ftx + dx, tz = ftz + dz;
                Tile* t = find(tx, tz);
                if (t && t->fine()) { t->lastUse = time; continue; }
                if (onDisk(tx, tz)) { fineTile(tx, tz); ++loads; }
            }
    evict();
    // autosave so a crash never loses more than half a minute of tracks
    if (time - lastSave_ > 30.0) {
        lastSave_ = time;
        for (auto& kv : tiles_)
            if (kv.second.saveDirty) saveTile(kv.second);
    }
    if (!erosion || tiles_.empty()) return;
    // optional erosion: one resident tile near the focus per frame, with an accumulated step
    std::vector<Tile*> near;
    for (auto& kv : tiles_) {
        Tile& t = kv.second;
        if (!t.fine()) continue;
        float cx = (t.tx + 0.5f) * kTile, cz = (t.tz + 0.5f) * kTile;
        if (std::fabs(cx - focus.x) < 120 && std::fabs(cz - focus.z) < 120) near.push_back(&t);
    }
    if (near.empty()) return;
    std::sort(near.begin(), near.end(), [](const Tile* a, const Tile* b) { return a->tx != b->tx ? a->tx < b->tx : a->tz < b->tz; });
    Tile& t = *near[erosionCursor_++ % near.size()];
    float step = dt * (float)near.size();   // each tile is visited every near.size() frames
    float sea = terrain_ ? terrain_->seaLevel : 0.0f;
    std::vector<int16_t> src = t.h;
    bool changed = false;
    int x0 = kRes, z0 = kRes, x1 = 0, z1 = 0;
    for (int z = 1; z < kRes - 1; ++z) {
        float wz = (t.tz * kRes + z + 0.5f) * kTexel;
        for (int x = 1; x < kRes - 1; ++x) {
            size_t i = (size_t)z * kRes + x;
            int v = src[i];
            if (v == 0) {
                if (src[i - 1] == 0 && src[i + 1] == 0 && src[i - kRes] == 0 && src[i + kRes] == 0) continue;
            }
            float wx = (t.tx * kRes + x + 0.5f) * kTexel;
            float ty = terrain_ ? terrain_->heightAt(wx, wz) : sea + 2;
            float nv = (float)v;
            if (ty < sea + 0.75f) {
                nv *= std::exp(-step / 14.0f);              // waves wash the swash zone flat
            } else if (wetness(ty) < 0.5f) {
                float lap = src[i - 1] + src[i + 1] + src[i - kRes] + src[i + kRes] - 4.0f * v;
                nv += lap * std::min(0.2f, step * 0.004f);  // wind slowly rounds off dry tracks
                nv *= std::exp(-step / 1800.0f);
            } else continue;
            // stochastic rounding: slow decay still reaches whole millimetres on average
            uint32_t hsh = (uint32_t)i * 2654435761u ^ (uint32_t)(now_ * 977.0) * 40503u;
            hsh ^= hsh >> 15; hsh *= 2246822519u; hsh ^= hsh >> 13;
            int q = (int)std::floor(nv + (hsh & 0xFFFF) / 65536.0f);
            if (q != v) {
                t.h[i] = (int16_t)q;
                changed = true;
                x0 = std::min(x0, x); z0 = std::min(z0, z); x1 = std::max(x1, x + 1); z1 = std::max(z1, z + 1);
            }
        }
    }
    if (changed) markDirty(t, x0, z0, x1, z1);
}

}  // namespace ag
