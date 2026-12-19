#include "voxel/TerrainSystem.h"

#include <algorithm>
#include <cmath>

namespace ag {

TerrainSystem::TerrainSystem(world::Terrain& t) : t_(t) {}

Vec3 TerrainSystem::normal(float x, float z) const {
    const float e = t_.spacing;
    float hl = t_.heightAt(x - e, z), hr = t_.heightAt(x + e, z);
    float hd = t_.heightAt(x, z - e), hu = t_.heightAt(x, z + e);
    return normalize(Vec3(hl - hr, 2 * e, hd - hu));
}

void TerrainSystem::tileOrigin(int tx, int tz, float& x0, float& z0) const {
    x0 = t_.originX + tx * kTerrainTileCells * t_.spacing;
    z0 = t_.originZ + tz * kTerrainTileCells * t_.spacing;
}

void TerrainSystem::tileOf(float x, float z, int& tx, int& tz) const {
    tx = (int)std::floor((x - t_.originX) / (kTerrainTileCells * t_.spacing));
    tz = (int)std::floor((z - t_.originZ) / (kTerrainTileCells * t_.spacing));
}

uint32_t TerrainSystem::tileVersion(int tx, int tz) const {
    auto it = versions_.find(packVoxel(tx, 0, tz));
    return it == versions_.end() ? 0 : it->second;
}

void TerrainSystem::bump(int ix, int iz) {
    // a sample on a tile border belongs to up to 4 tiles
    for (int dz = -1; dz <= 0; ++dz)
        for (int dx = -1; dx <= 0; ++dx) {
            int sx = ix + dx, sz = iz + dz;
            if (sx < 0 || sz < 0) continue;
            int tx = sx / kTerrainTileCells, tz = sz / kTerrainTileCells;
            versions_[packVoxel(tx, 0, tz)]++;
        }
    int tx = ix / kTerrainTileCells, tz = iz / kTerrainTileCells;
    versions_[packVoxel(tx, 0, tz)]++;
    if (log_.empty() || log_.back().tx != tx || log_.back().tz != tz) {
        if (log_.size() >= 8192) log_.erase(log_.begin(), log_.begin() + 4096);
        log_.push_back({++changeCounter_, tx, tz});
    }
}

bool TerrainSystem::changesSince(uint32_t since, std::vector<std::pair<int, int>>& tiles) const {
    tiles.clear();
    if (since >= changeCounter_) return true;
    if (log_.empty() || log_.front().counter > since + 1) return false;
    for (auto it = log_.rbegin(); it != log_.rend() && it->counter > since; ++it) tiles.push_back({it->tx, it->tz});
    std::sort(tiles.begin(), tiles.end());
    tiles.erase(std::unique(tiles.begin(), tiles.end()), tiles.end());
    return true;
}

uint8_t TerrainSystem::scorchAt(int ix, int iz) const {
    auto it = scorch_.find(packVoxel(ix, 0, iz));
    return it == scorch_.end() ? 0 : it->second;
}

bool TerrainSystem::crater(const Vec3& c, float radius, float depth) {
    if (t_.n < 2 || radius <= 0 || depth <= 0) return false;
    // Hard safety bounds: craters are bounded by warhead energy and NEVER wipe map-wide terrain.
    radius = std::clamp(radius, 0.5f, 34.0f);
    depth  = std::clamp(depth,  0.05f, 6.5f);
    const float sp = t_.spacing;
    int ix0 = std::max(0, (int)std::floor((c.x - radius * 1.35f - t_.originX) / sp));
    int ix1 = std::min(t_.n - 1, (int)std::ceil((c.x + radius * 1.35f - t_.originX) / sp));
    int iz0 = std::max(0, (int)std::floor((c.z - radius * 1.35f - t_.originZ) / sp));
    int iz1 = std::min(t_.n - 1, (int)std::ceil((c.z + radius * 1.35f - t_.originZ) / sp));
    bool changed = false;
    // Solid base layer floor: never carve deep voids below sea floor or through the map base.
    const float minH = t_.seaLevel - 2.5f;
    for (int iz = iz0; iz <= iz1; ++iz)
        for (int ix = ix0; ix <= ix1; ++ix) {
            float x = t_.originX + ix * sp, z = t_.originZ + iz * sp;
            float d = std::hypot(x - c.x, z - c.z) / radius;
            size_t i = (size_t)iz * t_.n + ix;
            float h = t_.heights[i] * t_.heightScale + t_.heightOffset;
            // explosion centre must be near the ground for the crater to form
            float above = c.y - h;
            if (above > radius) continue;
            float strength = 1.0f - std::max(0.0f, above) / radius;
            float dh = 0;
            if (d < 1.0f) dh = -depth * strength * (1.0f - d * d) * (1.0f - d * d);
            else if (d < 1.4f) dh = depth * 0.18f * strength * std::sin((d - 1.0f) / 0.4f * 3.14159f);
            uint8_t surf = t_.surface[i];
            if (surf == world::SURF_ASPHALT || surf == world::SURF_RUNWAY || surf == world::SURF_SIDEWALK ||
                surf == world::SURF_PLAZA) {
                dh *= 0.35f;   // paved roads/runways resist cratering and keep a solid sub-base
                if (dh < -3.2f) dh = -3.2f;
            }
            // Keep a solid dry-land base above sea level for small/medium warheads so roads never flood into the sky
            float cellFloor = (h > t_.seaLevel + 0.5f && depth < 3.0f) ? (t_.seaLevel + 0.25f) : minH;
            if (std::fabs(dh) < 0.005f) continue;
            float nh = std::max(cellFloor, h + dh);
            int q = (int)std::lround((nh - t_.heightOffset) / t_.heightScale);
            q = std::clamp(q, 0, 65535);
            if (q != t_.heights[i]) {
                t_.heights[i] = (uint16_t)q;
                changed = true;
                bump(ix, iz);
            }
            if (d < 1.25f) {
                uint8_t& s = scorch_[packVoxel(ix, 0, iz)];
                s = (uint8_t)std::min(255, s + (int)(200 * strength * (1.25f - d)));
                if (surf == world::SURF_GRASS || surf == world::SURF_FOREST || surf == world::SURF_PARK ||
                    surf == world::SURF_SCRUB)
                    t_.surface[i] = world::SURF_DIRT;
                bump(ix, iz);
            }
        }
    return changed;
}

void TerrainSystem::track(float x, float z, float radius, float depth) {
    const float sp = t_.spacing;
    int ix = (int)std::lround((x - t_.originX) / sp), iz = (int)std::lround((z - t_.originZ) / sp);
    if (ix < 0 || iz < 0 || ix >= t_.n || iz >= t_.n) return;
    size_t i = (size_t)iz * t_.n + ix;
    if (t_.surface[i] != world::SURF_SAND) return;
    float h = t_.heights[i] * t_.heightScale + t_.heightOffset;
    float base = t_.heightAt(x, z);
    if (h < base - depth) return;   // already deep enough
    float w = std::max(0.0f, 1.0f - std::hypot(t_.originX + ix * sp - x, t_.originZ + iz * sp - z) / std::max(radius, sp));
    int q = (int)std::lround((h - depth * w - t_.heightOffset) / t_.heightScale);
    q = std::clamp(q, 0, 65535);
    if (q != t_.heights[i]) { t_.heights[i] = (uint16_t)q; bump(ix, iz); }
}

void TerrainSystem::tileSamples(int tx, int tz, std::vector<float>& out) const {
    const int S = kTerrainTileCells + 1;
    out.resize((size_t)S * S);
    for (int z = 0; z < S; ++z)
        for (int x = 0; x < S; ++x)
            out[(size_t)z * S + x] = t_.sampleHeight(tx * kTerrainTileCells + x, tz * kTerrainTileCells + z);
}

void TerrainSystem::buildTileMesh(int tx, int tz, int step, std::vector<TerrainVertex>& verts,
                                  std::vector<uint32_t>& idx) const {
    verts.clear();
    idx.clear();
    step = std::max(1, step);
    const int cells = kTerrainTileCells;
    const int bx = tx * cells, bz = tz * cells;
    std::vector<int> xs, zs;
    for (int i = 0; i < cells; i += step) xs.push_back(i);
    xs.push_back(cells);
    zs = xs;
    const int W = (int)xs.size();
    auto makeVertex = [&](int ix, int iz, float yOffset) {
        TerrainVertex v{};
        int sx = std::clamp(ix, 0, t_.n - 1), sz = std::clamp(iz, 0, t_.n - 1);
        v.x = t_.originX + ix * t_.spacing;
        v.z = t_.originZ + iz * t_.spacing;
        v.y = t_.sampleHeight(sx, sz) + yOffset;
        float e = (float)step;
        float hl = t_.sampleHeight(sx - step, sz), hr = t_.sampleHeight(sx + step, sz);
        float hd = t_.sampleHeight(sx, sz - step), hu = t_.sampleHeight(sx, sz + step);
        Vec3 n = normalize(Vec3(hl - hr, 2 * e * t_.spacing, hd - hu));
        v.nx = (int8_t)std::lround(n.x * 127); v.ny = (int8_t)std::lround(n.y * 127); v.nz = (int8_t)std::lround(n.z * 127);
        v.surface = t_.surface[(size_t)sz * t_.n + sx];
        v.scorch = scorchAt(sx, sz);
        float h = v.y - yOffset;
        float wet = 1.0f - std::clamp((h - t_.seaLevel) / 1.6f, 0.0f, 1.0f);
        v.wet = (uint8_t)(wet * 255);
        return v;
    };
    for (int j = 0; j < W; ++j)
        for (int i = 0; i < W; ++i) verts.push_back(makeVertex(bx + xs[i], bz + zs[j], 0.0f));
    for (int j = 0; j + 1 < W; ++j)
        for (int i = 0; i + 1 < W; ++i) {
            uint32_t a = j * W + i, b = a + 1, c = a + W, d = c + 1;
            // CCW seen from above (+y): a(x0,z0) -> c(x0,z1) -> b(x1,z0)
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
    // skirts: duplicate border vertices 3 m lower and stitch (faces outward)
    float skirt = 1.5f + step * 0.75f;
    auto addSkirt = [&](std::vector<uint32_t> border, bool reverse) {
        uint32_t base = (uint32_t)verts.size();
        for (uint32_t k : border) {
            TerrainVertex v = verts[k];
            v.y -= skirt;
            verts.push_back(v);
        }
        for (size_t k = 0; k + 1 < border.size(); ++k) {
            uint32_t t0 = border[k], t1 = border[k + 1], b0 = base + (uint32_t)k, b1 = base + (uint32_t)k + 1;
            if (!reverse) idx.insert(idx.end(), {t0, t1, b0, t1, b1, b0});
            else idx.insert(idx.end(), {t0, b0, t1, t1, b0, b1});
        }
    };
    std::vector<uint32_t> south, north, west, east;
    for (int i = 0; i < W; ++i) { north.push_back(i); south.push_back((W - 1) * W + i); }
    for (int j = 0; j < W; ++j) { west.push_back(j * W); east.push_back(j * W + W - 1); }
    // north edge (z0) faces -z, south edge faces +z, west faces -x, east faces +x
    addSkirt(north, false);
    addSkirt(south, true);
    addSkirt(west, true);
    addSkirt(east, false);
}

}  // namespace ag
