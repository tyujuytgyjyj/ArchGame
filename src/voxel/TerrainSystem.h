// Terrain tiles (render + collision) and deformation (craters, scorch).
// The heightmap is 2 m per sample; craters lower samples smoothly so the
// terrain never gets holes. Each tile has a version so the renderer and the
// physics height field tiles know when to rebuild.
#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include "core/FlatSet.h"
#include "core/Math.h"
#include "world/WorldData.h"

namespace ag {

constexpr int kTerrainTileCells = 31;   // 32 samples per side -> 62 m tiles

struct TerrainVertex {
    float x, y, z;
    int8_t nx, ny, nz;
    uint8_t surface;
    uint8_t scorch;        // 0..255 burn/scorch amount (craters)
    uint8_t wet;           // 0..255 wetness (shoreline)
    uint8_t pad0, pad1;
};

class TerrainSystem {
public:
    explicit TerrainSystem(world::Terrain& t);
    world::Terrain& terrain() { return t_; }
    const world::Terrain& terrain() const { return t_; }

    float height(float x, float z) const { return t_.heightAt(x, z); }
    Vec3 normal(float x, float z) const;
    int tilesPerSide() const { return (t_.n - 1 + kTerrainTileCells - 1) / kTerrainTileCells; }
    void tileOrigin(int tx, int tz, float& x0, float& z0) const;
    void tileOf(float x, float z, int& tx, int& tz) const;
    uint32_t tileVersion(int tx, int tz) const;

    // Lowers terrain within radius (m) by up to depth with a smooth bowl, raises a
    // small rim, adds scorch. Returns true if anything changed.
    bool crater(const Vec3& center, float radius, float depth);
    // Marks tracks (tyres/footprints): slight depression in sand only.
    void track(float x, float z, float radius, float depth);
    uint8_t scorchAt(int ix, int iz) const;

    // Render mesh for one tile at a given step (1, 2, 4, 8 samples per quad).
    // Skirts are added on all borders to hide LOD cracks.
    void buildTileMesh(int tx, int tz, int step, std::vector<TerrainVertex>& verts, std::vector<uint32_t>& idx) const;
    // Height samples for a physics tile: (cells+1)^2 floats row-major.
    void tileSamples(int tx, int tz, std::vector<float>& out) const;
    // Change log for consumers that mirror the height field (GPU textures): every modified
    // tile is appended with a running counter. Returns false if 'since' is older than the log
    // (the consumer must then refresh everything).
    uint32_t changeCounter() const { return changeCounter_; }
    bool changesSince(uint32_t since, std::vector<std::pair<int, int>>& tiles) const;

private:
    void bump(int ix, int iz);
    world::Terrain& t_;
    std::unordered_map<uint64_t, uint32_t> versions_;
    std::unordered_map<uint64_t, uint8_t> scorch_;   // sample -> scorch
    struct Change { uint32_t counter; int tx, tz; };
    std::vector<Change> log_;
    uint32_t changeCounter_ = 0;
};

}  // namespace ag
