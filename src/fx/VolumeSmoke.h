// Volumetric smoke: a real 3D fluid simulation, not billboards.
//
//  * Staggered (MAC) grid: face velocities, cell-centred densities. Semi-Lagrangian advection, buoyancy from temperature,
//    settling of heavy dust, curl-noise turbulence, vorticity confinement, pressure projection (Jacobi) with solid walls and
//    open (outflow) domain edges, dissipation. Divergence sources make explosions push the air out.
//  * Geometry coupled: the voxel world is rasterised into the grid (full solid cells, plus walls thinner than a cell
//    that block the flow through a cell face). A hole carved in a wall (notifyCarved) opens a flow path at once.
//  * Sparse: space is covered by up to a few domains (anchored where smoke is emitted); inside a domain only the 8x8x8-cell
//    bricks that hold smoke, heat or motion (plus a one-brick halo) are simulated; a domain with nothing in it is released.
//  * Five kinds of smoke (explosion, concrete dust, wood smoke, glass dust, fire smoke) on three transport channels: buoyant
//    gas (colour from a soot field), coarse dust and fine dust (settle at different speeds).
//  * Quality presets set the cell size, the pressure iterations and the active-cell budget (LOW is meant for old integrated GPUs).
//
// The class knows nothing about the voxel world or the renderer: the world comes in through two callbacks, the picture goes
// out through packVolume() (one RGBA8 + one R8 3D texture per domain), so it can be tested headless.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "core/Math.h"

namespace ag {

enum class SmokeKind : uint8_t { Explosion = 0, ConcreteDust, WoodSmoke, GlassDust, FireSmoke, BrickDust, Count };
enum class SmokeQuality : uint8_t { Low = 0, Medium, High };

struct SmokeQualityParams {
    float cellM;          // cell size (m)
    int nx, ny, nz;       // cells per domain
    int pressureIters;    // Jacobi iterations per step
    int maxDomains;
    float stepSeconds;    // simulation step
    bool vorticity;
    int maxActiveCells;   // budget: above it, injection is throttled and low-density bricks are culled
    int marchSteps;       // ray-march steps of the renderer for this preset
    float noiseScale;     // strength of the fine procedural detail in the renderer
};

struct VolumeSmokeStats {
    int domains = 0;
    int activeBricks = 0;
    int activeCells = 0;
    int totalCells = 0;
    double massIn = 0, massOut = 0, massSettled = 0, massDissipated = 0, massNow = 0;
    double massClamped = 0;   // (part of massIn) mass that the flux step made negative and the clamp set back to zero   // arbitrary density units x m^3
    double emitDropped = 0;   // (not part of massIn) emissions entirely inside solid matter, with no open cell near them
    float lastStepMs = 0.0f;
    float maxStepMs = 0.0f;
    size_t memoryBytes = 0;
    uint64_t steps = 0;
    int cellsAfterStep = 0;       // active cells right after the last executed step (after the cap was applied; emissions between steps may add more)
    float rateScale = 1.0f;      // automatic degrade: the step length as a multiple of the preset's (1 = as designed)
    float capScale = 1.0f;       // automatic degrade: the share of the preset's active-cell budget in use (1 = all of it)
    // average milliseconds per step spent in: forces, vorticity, boundary+projection, velocity advection, density advection, bookkeeping
    float phaseMs[6] = {0, 0, 0, 0, 0, 0};
};

class VoxelWorld;
class TerrainSystem;

class VolumeSmoke {
public:
    using SolidFn = std::function<bool(int vx, int vy, int vz)>;   // is the world voxel solid (blocks air)?
    using GroundFn = std::function<float(float x, float z)>;       // terrain height (m)
    using ChunkFn = std::function<const uint8_t*(int cx, int cy, int cz)>;   // the voxels of a 32^3 chunk, or null if it is empty / not loaded (fast path of the mask bake)

    static const SmokeQualityParams& preset(SmokeQuality q);
    explicit VolumeSmoke(SmokeQuality q = SmokeQuality::Medium, float voxelSize = 0.125f);
    ~VolumeSmoke();

    void setQuality(SmokeQuality q);   // releases every domain
    SmokeQuality quality() const { return quality_; }
    // The automatic degrade (see step()) is on by default. Tests of the solver's own behaviour switch it off so that what they measure
    // does not depend on how fast the machine is.
    void setAutoDegrade(bool on) { autoDegrade_ = on; if (!on) { capScale_ = 1.0f; rateScale_ = 1.0f; } }
    void setWorld(SolidFn solid, GroundFn ground) { solid_ = std::move(solid); ground_ = std::move(ground); chunk_ = nullptr; }
    void clear();
    // The game's world: walls come from its voxels, the ground from the terrain; every voxel edit is picked up by update().
    void bindWorld(const VoxelWorld* world, const TerrainSystem* terrain);
    // Learns about the voxel edits since the last call (walls opened or closed), then steps.
    void update(float dt, const Vec3& wind = Vec3());
    void setEnabled(bool on) { enabled_ = on; if (!on) clear(); }
    bool enabled() const { return enabled_; }

    // Smoke of a given kind, `amount` density-metres^3 (about 1 = a thick cloud of one cubic metre), spread over a sphere of
    // radiusM (only into open air). velocity: initial air velocity of the emission (an explosion also pushes the air out radially).
    void emit(SmokeKind kind, const Vec3& pos, float amount, float radiusM, const Vec3& velocity = Vec3(), float heat = -1.0f);
    // Blast: air expansion (divergence source) of the given strength (m^3 of gas produced) plus the smoke.
    void emitBlast(const Vec3& pos, float energyMJ, float radiusM);

    // Voxels in [mn, mx] (world metres) changed: the solid mask of the bricks they touch is rebuilt at the next step.
    void notifyCarved(const Vec3& mn, const Vec3& mx);
    // Solid that is not in the voxel world: closed doors (their leaves are kinematic bodies, not voxels). Each box is in world
    // voxels, inclusive min / exclusive max. Boxes that appear or disappear rebuild the mask round them.
    struct VoxBox { int x0, y0, z0, x1, y1, z1; bool operator==(const VoxBox& o) const { return x0 == o.x0 && y0 == o.y0 && z0 == o.z0 && x1 == o.x1 && y1 == o.y1 && z1 == o.z1; } };
    void setBlockers(const std::vector<VoxBox>& boxes);
    const std::vector<VoxBox>& blockers() const { return blockers_; }

    void step(float dt, const Vec3& wind = Vec3());

    // Probes (for tests and gameplay)
    float densityAt(const Vec3& p) const;                       // total of the three channels
    float channelAt(const Vec3& p, int channel) const;          // 0 gas, 1 coarse dust, 2 fine dust, 3 the brick part of the coarse dust
    float tempAt(const Vec3& p) const;
    Vec3 velocityAt(const Vec3& p) const;
    double massIn(const Vec3& mn, const Vec3& mx) const;        // density integrated over a box
    bool active() const;
    const VolumeSmokeStats& stats() const { return stats_; }

    // Renderer interface
    struct DomainView {
        Vec3 origin;                // world position of the corner of cell 0
        float cellM = 1.0f;
        int nx = 0, ny = 0, nz = 0;
        uint32_t version = 0;       // changes whenever the content changed
        // The part of the domain that holds smoke (bricks with smoke, padded by a cell), in cells: only this box is packed and drawn.
        int cropMin[3] = {0, 0, 0};
        int cropDims[3] = {0, 0, 0};   // 0 when the domain is empty
    };
    int domainCount() const { return (int)domains_.size(); }
    bool domainView(int i, DomainView& v) const;
    // RGBA8 of the crop box (DomainView::cropMin/cropDims): R gas, G coarse dust, B fine dust, A soot (0 white .. 1 black); heat8: temperature.
    // Densities are encoded as min(1, d / kDensityFull).
    // rgba: gas, coarse dust, fine dust, soot; heatTint: two bytes per cell - temperature, and the tint of the coarse dust
    // (0 = concrete / plaster grey, 1 = brick red-brown)
    void packVolume(int i, std::vector<uint8_t>& rgba, std::vector<uint8_t>& heatTint) const;
    static constexpr float kDensityFull = 1.5f;
    static const float* kindColor(SmokeKind k);   // rgb albedo of a kind (for emitters / debris)

private:
    struct Domain;
    void syncEdits();
    Domain* domainFor(const Vec3& p, bool create);
    void refreshMask(Domain& d, int brick);
    void stepDomain(Domain& d, float dt, const Vec3& wind);

    SmokeQuality quality_;
    SmokeQualityParams qp_;
    float voxelSize_;
    SolidFn solid_;
    ChunkFn chunk_;
    GroundFn ground_;
    const VoxelWorld* world_ = nullptr;
    std::vector<VoxBox> blockers_;
    bool enabled_ = true;
    std::vector<Domain*> domains_;
    VolumeSmokeStats stats_;
    float accum_ = 0.0f;
    float capScale_ = 1.0f;
    float rateScale_ = 1.0f;
    bool autoDegrade_ = true;
    float time_ = 0.0f;
};

}  // namespace ag
