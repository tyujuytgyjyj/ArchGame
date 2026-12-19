// Deformable beach sand: a real height field (5 cm texels) on top of the 2 m terrain.
//
// The world is cut into 16 m tiles of 320 x 320 heights (int16, millimetres). A tile only
// exists once something has touched it. Touched tiles are saved compressed to
// world_save/sand/ and reloaded when you come back, so footprints, tyre ruts, wheel tracks
// and blast pits stay for as long as the save folder exists. Only the tiles near the player
// (and near anything that is currently making tracks) are kept in memory; a small
// 40 x 40 summary of every saved tile is kept for the distant (coarse) view.
//
// Stamps move material instead of deleting it: what is pressed out of a footprint or rut is
// pushed into a raised rim / side berms, and steep walls slump back to the angle of repose
// (wet sand holds steeper walls than dry sand). Optional erosion (off by default) lets wind
// smooth dry sand and waves wash out tracks below the swash line.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Math.h"

namespace world { struct Terrain; }

namespace ag {

class SandField {
public:
    static constexpr float kTexel = 0.05f;    // metres per height sample
    static constexpr int kRes = 320;          // samples per tile side
    static constexpr float kTile = 16.0f;     // metres per tile
    static constexpr int kCoarse = 40;        // coarse samples per tile side (0.4 m)
    static constexpr float kUnit = 0.001f;    // metres per stored unit (int16 -> +-32 m)

    struct Tile {
        int tx = 0, tz = 0;
        std::vector<int16_t> h;               // kRes * kRes, empty if only the coarse summary is loaded
        std::vector<int16_t> coarse;          // kCoarse * kCoarse (mean of 8 x 8 samples)
        uint32_t version = 1;                 // bumps on every change (GPU upload)
        int dx0 = 0, dz0 = 0, dx1 = kRes, dz1 = kRes;   // dirty rectangle since the last GPU upload
        bool gpuDirty = true;
        bool saveDirty = false;
        double lastUse = 0;
        bool fine() const { return !h.empty(); }
    };

    SandField() = default;
    ~SandField();
    // saveDir: e.g. "world_save/sand" (created on demand). terrain: for the sand mask and the shoreline.
    void init(const std::string& saveDir, const world::Terrain* terrain);
    void setBudget(int fineTiles) { budget_ = fineTiles < 16 ? 16 : fineTiles; }

    // ---- stamps (all positions in world metres; dir = horizontal walking / rolling direction)
    // A shoe print: heel + forefoot. speed (m/s) and landing (fall speed) make it deeper / scuffed.
    void footprint(float x, float z, float dirX, float dirZ, bool left, float massKg, float speed, float landing);
    // A tyre segment from (x0,z0) to (x1,z1): rut with tread pattern and side berms.
    // loadN = wheel load, slip 0..1 (skid / spin smears the rut), tread 0..1 pattern strength.
    void tire(float x0, float z0, float x1, float z1, float width, float loadN, float slip, float tread);
    // A shallow groove (dragged object, body sliding over sand).
    void drag(float x0, float z0, float x1, float z1, float width, float depth);
    // A blast pit with a rim (small charges, bullets, debris landing).
    void crater(float x, float z, float radius, float depth);
    // Water/wave/hose erosion without an explosion rim.
    void erodeAt(float x, float z, float radius, float depth);

    // Height of the sand surface above the 2 m terrain (metres, negative in a print).
    float offset(float x, float z);
    // How much sand there is at (x,z): 0 (no sand) .. 1.
    float sandiness(float x, float z) const;
    // Wetness model shared with the shader: 1 below the swash line .. 0 dry.
    float wetness(float terrainY) const;

    // Streaming, saving and (optional) erosion. Call once per frame.
    void update(const Vec3& focus, float dt, double time, bool erosion);
    void saveAll();
    void clearAll();   // deletes every track (and the saved files)

    // GPU mirror access
    Tile* find(int tx, int tz);
    const Tile* findCoarse(int tx, int tz) const;
    bool onDisk(int tx, int tz) const { return disk_.count(key(tx, tz)) != 0; }
    bool hasAny(int tx, int tz) const { return tiles_.count(key(tx, tz)) || onDisk(tx, tz); }
    // Makes the fine data of a tile resident if it exists on disk (returns null for untouched tiles).
    Tile* fineTile(int tx, int tz);
    uint32_t globalVersion() const { return globalVersion_; }
    const std::unordered_map<uint64_t, Tile>& tiles() const { return tiles_; }
    static uint64_t key(int tx, int tz) { return ((uint64_t)(uint32_t)tx << 32) | (uint32_t)tz; }
    static int tileOf(float x) { return (int)fastFloor(x / kTile); }

    // stats
    int residentFine() const { return fineCount_; }
    int savedTiles() const { return (int)disk_.size(); }
    uint64_t savedBytes() const { return savedBytes_; }
    int stampsThisSession() const { return stamps_; }

private:
    static float fastFloor(float v) { int i = (int)v; return (float)(i - (v < (float)i)); }
    Tile& touch(int tx, int tz);   // fine tile, created (flat) or loaded
    bool loadTile(Tile& t, bool fineToo);
    void saveTile(Tile& t);
    void evict();
    void updateCoarse(Tile& t, int x0, int z0, int x1, int z1);
    // generic stamp core: profile(px,pz) returns the wanted depression (m, >0 = lower) and a rim weight
    struct Box { float x0, z0, x1, z1; };
    void apply(const Box& b, float rimWidth, float rimFraction, float firmness,
               float (*depth)(const void* ctx, float x, float z, float& rim), const void* ctx);
    void relax(const Box& b, float wetY);
    void markDirty(Tile& t, int x0, int z0, int x1, int z1);
    // sample access in world texel coordinates
    int16_t* sampleRef(int ix, int iz, bool create);
    float sampleM(int ix, int iz);
    std::string path(int tx, int tz) const;

    std::string dir_;
    const world::Terrain* terrain_ = nullptr;
    std::unordered_map<uint64_t, Tile> tiles_;
    std::unordered_set<uint64_t> disk_;
    int budget_ = 64, fineCount_ = 0, stamps_ = 0;
    uint32_t globalVersion_ = 1;
    uint64_t savedBytes_ = 0;
    double now_ = 0, lastSave_ = 0;
    size_t erosionCursor_ = 0;
    Vec3 focus_;
};

}  // namespace ag
