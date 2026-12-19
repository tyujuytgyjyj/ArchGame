#include "game/WaterSim.h"
#include "game/SandField.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "core/Log.h"
#include "core/Settings.h"
#include "destruction/Destruction.h"
#include "physics/Physics.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"

// Real verbatim upstream karhu/terrain-erosion (MIT) shallow-water virtual-pipe solver
#include "Simulation/FluidSimulation.h"

#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>

namespace ag {

namespace {

constexpr float kRhoWater = 1000.0f;
constexpr float kGravity = 9.81f;
// karhu::Fluid::Simulation::simulateFlow uses pipe area A=5e-5, l=1.0 -> fluxFactor = 4.905e-4 * simDt.
// simDt = 14.0 gives stable CFL wave speed c_eff = 0.31 cells/substep.
constexpr double kKarhuSubstepDt = 14.0;
constexpr float kKarhuVelToPhys = 32.0f;  // Phase 10 conversion (fixed sub-steps per frame; kept for that mode)
constexpr float kWaveCellsPerSecond = 12.4f;   // m/s: shallow-water wave / bore speed both grids run at

inline uint32_t nextRng(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

inline float rng01(uint32_t& s) {
    return (float)(nextRng(s) & 0xFFFFFFu) / 16777216.0f;
}

}  // namespace

struct WaterSim::Impl {
    std::unique_ptr<SimulationState> state;
    std::unique_ptr<::Simulation::FluidSimulation> fluid;
    std::unique_ptr<SimulationState> macroState;
    std::unique_ptr<::Simulation::FluidSimulation> macroFluid;
};

WaterSim::WaterSim() = default;
WaterSim::~WaterSim() { shutdown(); }

void WaterSim::init(float seaLevel, int gridN, float cellSizeM) {
    shutdown();
    gridN_ = std::clamp(gridN, 32, 256);
    cellSizeM_ = std::max(0.25f, cellSizeM);
    seaLevel_ = seaLevel;
    impl_ = std::make_unique<Impl>();
    impl_->state = std::make_unique<SimulationState>((uint)gridN_, (uint)gridN_);
    impl_->fluid = std::make_unique<::Simulation::FluidSimulation>(*impl_->state);
    for (int z = 0; z < gridN_; ++z) {
        for (int x = 0; x < gridN_; ++x) {
            impl_->state->water(z, x) = 0.0f;
            impl_->state->terrain(z, x) = seaLevel_;
            impl_->state->suspendedSediment(z, x) = 0.0f;
        }
    }
    stats_ = {};
    stats_.gridN = gridN_;
    stats_.cellSizeM = cellSizeM_;
    centered_ = false;
    initialized_ = true;
}

void WaterSim::shutdown() {
    impl_.reset();
    voxelFluid_.clear();
    macroInitialized_ = false;
    macroActiveTime_ = 0.0f;
    initialized_ = false;
    centered_ = false;
    stats_ = {};
}

void WaterSim::setRainIntensity(float intensity) {
    rainIntensity_ = std::clamp(intensity, 0.0f, 1.0f);
    stats_.rainIntensity = rainIntensity_;
}

void WaterSim::triggerWave(float heightM, float durationS, Vec2 dir) {
    surgeHeightM_ = std::clamp(heightM, 1.0f, 22.0f);
    surgeTimeLeft_ = std::clamp(durationS, 0.5f, 60.0f);
    macroActiveTime_ = std::max(macroActiveTime_, surgeTimeLeft_ + 35.0f);
    float dl = std::sqrt(dir.x * dir.x + dir.y * dir.y);
    surgeDir_ = (dl > 1e-4f) ? Vec2(dir.x / dl, dir.y / dl) : Vec2(1.0f, 0.0f);
    waveOriginPending_ = true;   // resolved against the terrain on the next step
    macroRecenterPending_ = true;
    macroActiveTime_ = std::max(macroActiveTime_, surgeTimeLeft_ + 150.0f);   // long enough to arrive and run up
    stats_.surgeTimeLeft = surgeTimeLeft_;
    stats_.macroTsunamiActive = true;
}

void WaterSim::injectHoseWater(const Vec3& wp, float volumeM3, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    voxelFluid_.inject(wp, volumeM3, voxels, terrain);
}

void WaterSim::initMacroGrid(const TerrainSystem& terrain) {
    if (macroInitialized_ || !impl_) return;
    impl_->macroState = std::make_unique<SimulationState>((uint)kMacroN, (uint)kMacroN);
    impl_->macroFluid = std::make_unique<::Simulation::FluidSimulation>(*impl_->macroState);
    // macroOriginX_ / Z_: the world centre by default, re-centred on the player for a new tsunami
    for (int z = 0; z < kMacroN; ++z) {
        float wz = macroOriginZ_ + (z + 0.5f) * kMacroCellM;
        for (int x = 0; x < kMacroN; ++x) {
            float wx = macroOriginX_ + (x + 0.5f) * kMacroCellM;
            float bed = terrain.height(wx, wz);
            impl_->macroState->terrain(z, x) = bed;
            impl_->macroState->water(z, x) = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
            impl_->macroState->suspendedSediment(z, x) = 0.0f;
        }
    }
    macroInitialized_ = true;
}

void WaterSim::stepMacroTsunami(float dt, const TerrainSystem& terrain) {
    if (macroActiveTime_ > 0.0f && surgeTimeLeft_ <= 0.0f) macroActiveTime_ = std::max(0.0f, macroActiveTime_ - dt);
    if (macroActiveTime_ <= 0.0f) {
        stats_.macroTsunamiActive = false;
        stats_.macroWetCells = 0;
        stats_.macroMaxDepthM = 0.0f;
        return;
    }
    if (!macroInitialized_) initMacroGrid(terrain);

    // The city grid is re-centred on the player for a new tsunami (the 4 km around them, so the
    // coast they are near is inside it). The wave starts offshore - 300 m beyond the first open
    // water up-wave of the player in the direction they launched it, or, if that direction is
    // land for 1.9 km, from the nearest open sea towards them - so it arrives in tens of seconds
    // and both grids carry the same wave.
    if (macroRecenterPending_ && couplingMode_ == 1) {
        macroRecenterPending_ = false;
        const float half = 0.5f * kMacroN * kMacroCellM;
        float cx = std::floor(lastFocus_.x / kMacroCellM) * kMacroCellM, cz = std::floor(lastFocus_.z / kMacroCellM) * kMacroCellM;
        macroOriginX_ = cx - half;
        macroOriginZ_ = cz - half;
        macroInitialized_ = false;
        initMacroGrid(terrain);
    }
    if (waveOriginPending_ && couplingMode_ == 1) {
        waveOriginPending_ = false;
        Vec2 f(lastFocus_.x, lastFocus_.z), o;
        float reach = 0.5f * kMacroN * kMacroCellM - 3 * kMacroCellM;
        float d = seaAlong(terrain, f, Vec2(-surgeDir_.x, -surgeDir_.y), reach, &o);
        if (d < 0) {
            float best = 1e9f;
            for (int k = 0; k < 32; ++k) {
                float a = k * (2 * kPi / 32);
                Vec2 dir(std::cos(a), std::sin(a));
                Vec2 ok;
                float dk = seaAlong(terrain, f, dir, reach, &ok);
                if (dk >= 0 && dk < best) { best = dk; o = ok; surgeDir_ = Vec2(-dir.x, -dir.y); }
            }
            d = best < 1e8f ? best : -1.0f;
        }
        waveOrigin_ = d >= 0 ? o : Vec2(1e5f, 1e5f);   // no sea in reach: the Phase 10 edge wave
        nestedWave_ = d >= 0;
        if (!nestedWave_ && (macroOriginX_ != -0.5f * kMacroN * kMacroCellM || macroOriginZ_ != -0.5f * kMacroN * kMacroCellM)) {
            macroOriginX_ = macroOriginZ_ = -0.5f * kMacroN * kMacroCellM;   // the Phase 10 world-centred grid
            macroInitialized_ = false;
            initMacroGrid(terrain);
        }
    }
    // Inject colossal single-direction tsunami wall along the upwind ocean edge of the entire 4x4 km city
    if (surgeTimeLeft_ > 0.0f && couplingMode_ == 1 && nestedWave_) {
        // the offshore line: a 48 m band of open water across the wave direction, raised for the
        // surge duration -> one wave train that both grids see
        for (int z = 1; z < kMacroN - 1; ++z) {
            float wz = macroOriginZ_ + (z + 0.5f) * kMacroCellM;
            for (int x = 1; x < kMacroN - 1; ++x) {
                float wx = macroOriginX_ + (x + 0.5f) * kMacroCellM;
                float s = (wx - waveOrigin_.x) * surgeDir_.x + (wz - waveOrigin_.y) * surgeDir_.y;
                float along = -(wx - waveOrigin_.x) * surgeDir_.y + (wz - waveOrigin_.y) * surgeDir_.x;
                if (s < -48.0f || s > 0.0f || std::fabs(along) > 400.0f) continue;
                float bed = impl_->macroState->terrain(z, x);
                if (bed > seaLevel_ - 0.5f) continue;
                float targetDepth = seaLevel_ + surgeHeightM_ - bed;
                float& w = impl_->macroState->water(z, x);
                if (w < targetDepth) w = w + (targetDepth - w) * 0.65f;
            }
        }
    } else if (surgeTimeLeft_ > 0.0f) {
        bool injectXMin = (surgeDir_.x >= 0.35f);
        bool injectXMax = (surgeDir_.x <= -0.35f);
        bool injectZMin = (surgeDir_.y >= 0.35f);
        bool injectZMax = (surgeDir_.y <= -0.35f);
        if (!injectXMin && !injectXMax && !injectZMin && !injectZMax) injectXMin = true;

        for (int z = 1; z < kMacroN - 1; ++z) {
            for (int x = 1; x < kMacroN - 1; ++x) {
                bool band = (injectXMin && x <= 14) || (injectXMax && x >= kMacroN - 15) ||
                            (injectZMin && z <= 14) || (injectZMax && z >= kMacroN - 15);
                if (!band) continue;
                float bed = impl_->macroState->terrain(z, x);
                float targetSurf = std::max(seaLevel_, bed) + surgeHeightM_;
                float targetDepth = std::max(0.0f, targetSurf - bed);
                float& w = impl_->macroState->water(z, x);
                if (w < targetDepth) w = w + (targetDepth - w) * 0.65f;
            }
        }
    }

    // Advance the city grid in real time. The virtual-pipe solver moves a wave 0.31 cells per
    // sub-step of kKarhuSubstepDt whatever the depth; at 16 m cells the Phase 10 schedule (4 per
    // frame) ran a tsunami at ~600 m/s. Calibrated: the bore of an 8 m tsunami runs at ~12 m/s
    // (sqrt(g (h + H)) on the shelf), the same speed as the 1 m grid below.
    if (couplingMode_ == 1 && nestedWave_) {
        float units = kWaveCellsPerSecond / kMacroCellM / 0.31f * dt;   // sub-steps of kKarhuSubstepDt this frame
        int n = std::max(1, (int)std::ceil(units));
        for (int s = 0; s < n; ++s) impl_->macroFluid->simulateFlow(kKarhuSubstepDt * (double)(units / n));
    } else {
        for (int s = 0; s < 4; ++s) impl_->macroFluid->simulateFlow(kKarhuSubstepDt);
    }

    int mWet = 0;
    float mMax = 0.0f;
    for (int z = 1; z < kMacroN - 1; ++z) {
        for (int x = 1; x < kMacroN - 1; ++x) {
            float& h = impl_->macroState->water(z, x);
            if (!std::isfinite(h) || h < 0.0f) h = 0.0f;
            if (h > 45.0f) h = 45.0f;
            float bed = impl_->macroState->terrain(z, x);
            if (h > 0.15f && ((bed >= seaLevel_ + 0.55f && macroActiveTime_ > 0.0f) || bed + h > seaLevel_ + 0.65f)) {
                ++mWet;
                if (h > mMax) mMax = h;
            }
        }
    }
    stats_.macroTsunamiActive = (macroActiveTime_ > 0.0f || mWet > 0);
    stats_.macroWetCells = mWet;
    stats_.macroMaxDepthM = mMax;
}

float WaterSim::macroDepthAt(float wx, float wz) const {
    if (!macroInitialized_ || !impl_ || !impl_->macroState) return 0.0f;
    int x = (int)std::floor((wx - macroOriginX_) / kMacroCellM);
    int z = (int)std::floor((wz - macroOriginZ_) / kMacroCellM);
    if (x < 0 || x >= kMacroN || z < 0 || z >= kMacroN) return 0.0f;
    return impl_->macroState->water(z, x);
}

// Real velocity (m/s) of the local grid at a cell. The solver's velocity is metres per solver
// time unit; in real-time mode the grid runs kKarhuSubstepDt * (wave speed / 0.31 cells) units per
// second, so that is the scale. Thin films (a few mm of rain on a slope) have no meaningful
// velocity: it is faded out below 10 cm, and capped at 30 m/s.
float WaterSim::surfaceSmooth(float wx, float wz) const {
    if (!initialized_ || !centered_) return -1e9f;
    float fx = (wx - originX_) / cellSizeM_ - 0.5f, fz = (wz - originZ_) / cellSizeM_ - 0.5f;
    int x0 = (int)std::floor(fx), z0 = (int)std::floor(fz);
    float tx = fx - x0, tz = fz - z0, sum = 0, wsum = 0;
    for (int k = 0; k < 4; ++k) {
        int x = x0 + (k & 1), z = z0 + (k >> 1);
        if (x < 0 || x >= gridN_ || z < 0 || z >= gridN_) continue;
        float h = impl_->state->water(z, x);
        if (h < 0.02f) continue;
        float w = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? tz : 1 - tz);
        sum += (impl_->state->terrain(z, x) + h) * w;
        wsum += w;
    }
    return wsum > 1e-4f ? sum / wsum : -1e9f;
}

float WaterSim::verticalVelocityAt(float wx, float wz, float y) const {
    if (!initialized_ || !centered_ || prevDepth_.size() != (size_t)gridN_ * gridN_ || lastDt_ <= 0) return 0.0f;
    int x = (int)std::floor((wx - originX_) / cellSizeM_), z = (int)std::floor((wz - originZ_) / cellSizeM_);
    if (x < 0 || x >= gridN_ || z < 0 || z >= gridN_) return 0.0f;
    float h = impl_->state->water(z, x);
    if (h < 0.05f) return 0.0f;
    float w = (h - prevDepth_[(size_t)z * gridN_ + x]) / lastDt_;
    float bed = impl_->state->terrain(z, x);
    return std::clamp(w, -10.0f, 10.0f) * std::clamp((y - bed) / h, 0.0f, 1.0f);
}

Vec2 WaterSim::cellVelocity(int z, int x) const {
    float u = impl_->fluid->uVel(z, x), v = impl_->fluid->vVel(z, x);
    if (!std::isfinite(u) || !std::isfinite(v)) return Vec2(0, 0);
    if (couplingMode_ == 0) return Vec2(u * kKarhuVelToPhys, v * kKarhuVelToPhys);
    const float scale = (float)kKarhuSubstepDt * kWaveCellsPerSecond / cellSizeM_ / 0.31f * cellSizeM_;
    float h = impl_->state->water(z, x);
    float k = scale * std::clamp(h / 0.1f, 0.0f, 1.0f);
    Vec2 r(u * k, v * k);
    float m = std::sqrt(r.x * r.x + r.y * r.y);
    return m > 30.0f ? Vec2(r.x * 30.0f / m, r.y * 30.0f / m) : r;
}

float WaterSim::macroSurfaceAt(float wx, float wz, float* depthOut) const {
    if (depthOut) *depthOut = 0.0f;
    if (!macroInitialized_ || !impl_ || !impl_->macroState) return -1e9f;
    float fx = (wx - macroOriginX_) / kMacroCellM - 0.5f, fz = (wz - macroOriginZ_) / kMacroCellM - 0.5f;
    int x0 = (int)std::floor(fx), z0 = (int)std::floor(fz);
    float tx = fx - x0, tz = fz - z0;
    // wet-aware bilinear: dry neighbours do not drag the surface down into the ground
    float sum = 0, wsum = 0, dsum = 0;
    for (int k = 0; k < 4; ++k) {
        int x = std::clamp(x0 + (k & 1), 0, kMacroN - 1), z = std::clamp(z0 + (k >> 1), 0, kMacroN - 1);
        float w = ((k & 1) ? tx : 1 - tx) * ((k >> 1) ? tz : 1 - tz);
        float h = impl_->macroState->water(z, x);
        if (h < 0.05f) continue;
        sum += (impl_->macroState->terrain(z, x) + h) * w;
        dsum += h * w;
        wsum += w;
    }
    if (wsum < 1e-4f) return -1e9f;
    if (depthOut) *depthOut = dsum / wsum;
    return sum / wsum;
}

// Nesting the 4 km tsunami grid (16 m cells) into the local 1 m grid. The rim of the local grid
// takes the macro water SURFACE (bilinear), converted to a depth over the local, finer bed - not
// the macro depth, which belongs to a 16 m average bed and gave steps and seams - and the rim is
// relaxed both ways (raised and drained), so the wave passes in and out without piling up. The
// interior then feeds back: macro cells under the local grid take its mean surface (two-way), so
// the two meshes agree where they overlap.
float WaterSim::seaAlong(const TerrainSystem& terrain, Vec2 p, Vec2 d, float maxDist, Vec2* origin) const {
    float start = -1;
    for (float s = 0; s < maxDist; s += 8.0f) {
        Vec2 q(p.x + d.x * s, p.y + d.y * s);
        float off = std::max(std::fabs(q.x - (macroOriginX_ + 0.5f * kMacroN * kMacroCellM)), std::fabs(q.y - (macroOriginZ_ + 0.5f * kMacroN * kMacroCellM)));
        if (off > 0.5f * kMacroN * kMacroCellM - 2 * kMacroCellM) break;   // stay inside the city grid
        if (terrain.height(q.x, q.y) < seaLevel_ - 1.5f) {
            if (start < 0) start = s;
            if (s - start >= 300.0f) {
                // open sea, not a river or a canal: 150 m out, water 200 m to either side too
                Vec2 m(p.x + d.x * (start + 150.0f), p.y + d.y * (start + 150.0f)), side(-d.y, d.x);
                bool open = true;
                for (float l : {-200.0f, -100.0f, 100.0f, 200.0f})
                    open = open && terrain.height(m.x + side.x * l, m.y + side.y * l) < seaLevel_ - 1.0f;
                if (!open) return -1.0f;
                // the launch line: the first open water, but no nearer than just outside the
                // local detail grid (so the wave is seen coming in)
                float launch = std::max(start, 54.0f);
                if (origin) *origin = Vec2(p.x + d.x * launch, p.y + d.y * launch);
                return start;
            }
        } else {
            start = -1;
        }
    }
    return -1.0f;
}

void WaterSim::coupleMacroToLocal(float dt) {
    if (!macroInitialized_ || !stats_.macroTsunamiActive) { stats_.seamRmsM = stats_.seamMaxM = 0; return; }
    const int N = gridN_;
    // the Phase 10 rim coupling: the comparison mode, and the stylized edge wave on maps / spots
    // with no open sea in reach
    if (couplingMode_ == 0 || !nestedWave_) {
        for (int z = 1; z < N - 1; ++z) {
            float wz = originZ_ + (z + 0.5f) * cellSizeM_;
            for (int x = 1; x < N - 1; ++x) {
                bool onRim = (x <= 3 || x >= N - 4 || z <= 3 || z >= N - 4);
                if (!onRim) continue;
                float wx = originX_ + (x + 0.5f) * cellSizeM_;
                float mh = macroDepthAt(wx, wz);
                if (mh > 0.25f) {
                    float& lw = impl_->state->water(z, x);
                    if (lw < mh) lw = lw + (mh - lw) * 0.45f;
                }
            }
        }
    } else {
        const int rim = 4;
        float k = 1.0f - std::exp(-dt * 9.0f);   // ~0.1 s relaxation, frame-rate independent
        for (int z = 1; z < N - 1; ++z) {
            float wz = originZ_ + (z + 0.5f) * cellSizeM_;
            for (int x = 1; x < N - 1; ++x) {
                int e = std::min(std::min(x, N - 1 - x), std::min(z, N - 1 - z));
                if (e > rim) continue;
                float wx = originX_ + (x + 0.5f) * cellSizeM_;
                float md;
                float ms = macroSurfaceAt(wx, wz, &md);
                float bed = impl_->state->terrain(z, x);
                float& lw = impl_->state->water(z, x);
                float target = ms > -1e8f ? std::max(0.0f, ms - bed) : 0.0f;
                if (ms < -1e8f && bed < seaLevel_) target = seaLevel_ - bed;
                // outermost cells follow the macro fully, the inner rim cells blend into the solution
                float w = k * (1.0f - (float)e / (rim + 1));
                lw += (target - lw) * w;
            }
        }
        // two-way: macro cells covered by the local interior take its mean surface
        const int span = (int)(kMacroCellM / cellSizeM_);
        for (int mz = 0; mz < kMacroN; ++mz) {
            float cz0 = macroOriginZ_ + mz * kMacroCellM;
            int lz0 = (int)std::floor((cz0 - originZ_) / cellSizeM_);
            if (lz0 < rim + 2 || lz0 + span > N - rim - 2) continue;
            for (int mx = 0; mx < kMacroN; ++mx) {
                float cx0 = macroOriginX_ + mx * kMacroCellM;
                int lx0 = (int)std::floor((cx0 - originX_) / cellSizeM_);
                if (lx0 < rim + 2 || lx0 + span > N - rim - 2) continue;
                float vol = 0;
                for (int z = lz0; z < lz0 + span; ++z)
                    for (int x = lx0; x < lx0 + span; ++x) vol += impl_->state->water(z, x);
                float meanDepthOverLocal = vol / (float)(span * span);
                // same water volume per area -> depth over the macro bed
                float& mw = impl_->macroState->water(mz, mx);
                mw += (meanDepthOverLocal - mw) * k;
            }
        }
    }
    // seam diagnostics: local vs macro surface in the band where both meshes are drawn
    double s2 = 0;
    float mx = 0;
    int n = 0;
    for (int z = 4; z < N - 4; ++z) {
        for (int x = 4; x < N - 4; ++x) {
            int e = std::min(std::min(x, N - 1 - x), std::min(z, N - 1 - z));
            if (e > 12) continue;
            float wx = originX_ + (x + 0.5f) * cellSizeM_, wz = originZ_ + (z + 0.5f) * cellSizeM_;
            float md;
            float ms = macroSurfaceAt(wx, wz, &md);
            float lh = impl_->state->water(z, x);
            if (ms < -1e8f || md < 0.3f || lh < 0.3f) continue;
            float d = std::fabs((impl_->state->terrain(z, x) + lh) - ms);
            s2 += d * d;
            mx = std::max(mx, d);
            ++n;
        }
    }
    stats_.seamRmsM = n ? (float)std::sqrt(s2 / n) : 0.0f;
    stats_.seamMaxM = mx;
}

void WaterSim::recenter(const Vec3& focus, const TerrainSystem& terrain) {
    const float span = (float)gridN_ * cellSizeM_;
    const float snap = 16.0f * cellSizeM_;
    float targetX = std::floor((focus.x - span * 0.5f) / snap) * snap;
    float targetZ = std::floor((focus.z - span * 0.5f) / snap) * snap;

    if (!centered_) {
        originX_ = targetX;
        originZ_ = targetZ;
        centered_ = true;
        syncBedHeights(terrain);
        // Seed initial ocean water for submerged cells
        for (int z = 0; z < gridN_; ++z) {
            for (int x = 0; x < gridN_; ++x) {
                float bed = impl_->state->terrain(z, x);
                impl_->state->water(z, x) = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
            }
        }
        return;
    }

    int shiftX = (int)std::lround((targetX - originX_) / cellSizeM_);
    int shiftZ = (int)std::lround((targetZ - originZ_) / cellSizeM_);
    if (std::abs(shiftX) < 16 && std::abs(shiftZ) < 16) return;

    std::vector<float> newWater((size_t)gridN_ * gridN_, 0.0f);
    std::vector<float> newL((size_t)gridN_ * gridN_, 0.0f);
    std::vector<float> newR((size_t)gridN_ * gridN_, 0.0f);
    std::vector<float> newT((size_t)gridN_ * gridN_, 0.0f);
    std::vector<float> newB((size_t)gridN_ * gridN_, 0.0f);

    for (int z = 0; z < gridN_; ++z) {
        int oz = z + shiftZ;
        for (int x = 0; x < gridN_; ++x) {
            int ox = x + shiftX;
            size_t di = (size_t)z * gridN_ + x;
            if (ox >= 0 && ox < gridN_ && oz >= 0 && oz < gridN_) {
                newWater[di] = impl_->state->water(oz, ox);
                newL[di] = impl_->fluid->lFlux(oz, ox);
                newR[di] = impl_->fluid->rFlux(oz, ox);
                newT[di] = impl_->fluid->tFlux(oz, ox);
                newB[di] = impl_->fluid->bFlux(oz, ox);
            } else {
                float wx = targetX + (x + 0.5f) * cellSizeM_;
                float wz = targetZ + (z + 0.5f) * cellSizeM_;
                float bed = terrain.height(wx, wz);
                newWater[di] = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
            }
        }
    }

    originX_ = targetX;
    originZ_ = targetZ;
    for (int z = 0; z < gridN_; ++z) {
        for (int x = 0; x < gridN_; ++x) {
            size_t si = (size_t)z * gridN_ + x;
            impl_->state->water(z, x) = newWater[si];
            impl_->fluid->lFlux(z, x) = newL[si];
            impl_->fluid->rFlux(z, x) = newR[si];
            impl_->fluid->tFlux(z, x) = newT[si];
            impl_->fluid->bFlux(z, x) = newB[si];
        }
    }
    syncBedHeights(terrain);
}

void WaterSim::syncBedHeights(const TerrainSystem& terrain) {
    for (int z = 0; z < gridN_; ++z) {
        float wz = originZ_ + (z + 0.5f) * cellSizeM_;
        for (int x = 0; x < gridN_; ++x) {
            float wx = originX_ + (x + 0.5f) * cellSizeM_;
            float off = sand_ ? sand_->offset(wx, wz) : 0.0f;
            impl_->state->terrain(z, x) = terrain.height(wx, wz) + off;
        }
    }
}

void WaterSim::applyOceanAndRain(float dt, const TerrainSystem& terrain) {
    (void)terrain;
    wavePhase_ += dt * 1.45f;
    // Natural coastal swash oscillation (clamped so WaterSim never spills blocky cells onto dry beach during storms;
    // shoreline swash & wet-sand film are rendered smoothly per-pixel by the ocean/terrain shaders)
    const float swashAmp = 0.15f + 0.25f * seaState_;
    const float swashLevel = seaLevel_ + swashAmp * std::sin(wavePhase_);

    // 1. Drain shallow residual sheets on land when no tsunami is active (rain wetness/puddles are handled per-pixel in Shaders.h)
    if (surgeTimeLeft_ <= 0.0f && !stats_.macroTsunamiActive) {
        const float drain = std::exp(-dt * 2.5f);
        for (int z = 1; z < gridN_ - 1; ++z) {
            for (int x = 1; x < gridN_ - 1; ++x) {
                float bed = impl_->state->terrain(z, x);
                float& h = impl_->state->water(z, x);
                if (bed >= seaLevel_ + 0.20f && h > 0.0f && h < 0.18f) {
                    h *= drain;
                    if (h < 0.002f) h = 0.0f;
                }
            }
        }
    }

    // 2. Ocean boundary + natural coastal wave swash
    //    (skip interior ocean damping while a surge/tsunami wave is propagating)
    for (int z = 0; z < gridN_; ++z) {
        for (int x = 0; x < gridN_; ++x) {
            float bed = impl_->state->terrain(z, x);
            bool onEdge = (x <= 1 || x >= gridN_ - 2 || z <= 1 || z >= gridN_ - 2);
            if (bed < seaLevel_ - 0.15f) {
                if (surgeTimeLeft_ <= 0.0f && !(couplingMode_ == 1 && stats_.macroTsunamiActive)) {
                    float localWave = swashLevel + 0.25f * std::sin(wavePhase_ * 1.3f + (float)(x + z) * 0.12f);
                    float targetDepth = std::max(0.0f, localWave - bed);
                    float cur = impl_->state->water(z, x);
                    // the swell enters at the deep-water edge and travels in as a real wave; inside,
                    // only a weak pull holds the mean sea level (Phase 10 pulled every cell 12 % a
                    // frame, a body force that read as strong currents once velocities were real)
                    float alpha = onEdge ? 0.65f : (couplingMode_ == 1 ? 1.0f - std::exp(-dt * 0.25f) : 0.12f);
                    impl_->state->water(z, x) = cur + (targetDepth - cur) * alpha;
                }
            } else if (onEdge && bed > seaLevel_ + 0.2f) {
                // Open outflow boundary on dry inland edges so water doesn't bounce artificially
                impl_->state->water(z, x) *= 0.85f;
            }
        }
    }

    // 3. Coastal surge / tsunami: in the nested mode the wave comes in through the rim from the
    // city grid (one consistent wave); the Phase 10 mode raised the local edge on its own
    if (surgeTimeLeft_ > 0.0f && couplingMode_ == 1 && nestedWave_) surgeTimeLeft_ = std::max(0.0f, surgeTimeLeft_ - dt);
    else if (surgeTimeLeft_ > 0.0f) {
        surgeTimeLeft_ = std::max(0.0f, surgeTimeLeft_ - dt);
        // Inject surge along whichever edge is upwind of surgeDir_ (or deep ocean cells)
        bool injectXMin = (surgeDir_.x >= 0.35f);
        bool injectXMax = (surgeDir_.x <= -0.35f);
        bool injectZMin = (surgeDir_.y >= 0.35f);
        bool injectZMax = (surgeDir_.y <= -0.35f);
        if (!injectXMin && !injectXMax && !injectZMin && !injectZMax) injectXMin = true;

        for (int z = 1; z < gridN_ - 1; ++z) {
            for (int x = 1; x < gridN_ - 1; ++x) {
                bool band = (injectXMin && x <= 10) || (injectXMax && x >= gridN_ - 11) ||
                            (injectZMin && z <= 10) || (injectZMax && z >= gridN_ - 11);
                if (!band) continue;
                float bed = impl_->state->terrain(z, x);
                float targetSurf = std::max(seaLevel_, bed) + surgeHeightM_;
                float targetDepth = std::max(0.0f, targetSurf - bed);
                if (impl_->state->water(z, x) < targetDepth) {
                    impl_->state->water(z, x) = impl_->state->water(z, x) + (targetDepth - impl_->state->water(z, x)) * 0.70f;
                }
            }
        }
    }
}

void WaterSim::applyHydrodynamicInteraction(float dt, VoxelWorld& voxels, Destruction& destruction,
                                            Physics& /*physics*/, const Settings& settings) {
    hydroCooldown_ -= dt;
    hydroAccum_ += dt;
    float peakP = 0.0f;
    int carvedThisFrame = 0;
    const int dq = std::clamp(settings.video.destructionQuality, 0, 3);
    const int maxWaveCarves = (dq <= 0) ? 4 : (dq == 1 ? 8 : 16);
    const int maxImpacts = 6;

    // Wave pressure against the walls: dynamic 1/2 rho v^2 plus hydrostatic rho g h (so the
    // lowest floors take the most). A wall breaks at once above its material's limit; below it,
    // sustained pressure over ~40 % of the limit wears it away progressively (erosion of the
    // ground floor before a building goes).
    if (hydroCooldown_ <= 0.0f) {
        const float tick = hydroAccum_;
        hydroAccum_ = 0;
        hydroCooldown_ = 0.08f;
        const int stride = (dq <= 0) ? 2 : 1;
        for (int z = 2; z < gridN_ - 2 && carvedThisFrame < maxWaveCarves; z += stride) {
            for (int x = 2; x < gridN_ - 2 && carvedThisFrame < maxWaveCarves; x += stride) {
                float h = impl_->state->water(z, x);
                if (h < 0.35f) continue;
                Vec2 cv = cellVelocity(z, x);
                float u = cv.x, v = cv.y;
                float spd2 = u * u + v * v;
                float pPa = 0.5f * kRhoWater * spd2 + kRhoWater * kGravity * h;
                if (pPa > peakP) peakP = pPa;
                if (pPa < 6000.0f) continue;

                float wx = originX_ + (x + 0.5f) * cellSizeM_;
                float wz = originZ_ + (z + 0.5f) * cellSizeM_;
                float bed = impl_->state->terrain(z, x);
                // the wall is downstream: one cell ahead along the flow
                float spd = std::sqrt(spd2);
                float ax = spd > 0.5f ? u / spd : 0, az = spd > 0.5f ? v / spd : 0;
                float hx = wx + ax * cellSizeM_ * 0.75f, hz = wz + az * cellSizeM_ * 0.75f;
                int vx = (int)std::floor(hx / VS);
                int vz = (int)std::floor(hz / VS);
                int vy0 = (int)std::floor((bed + 0.15f) / VS);
                int vy1 = (int)std::floor((bed + std::min(h, 6.0f)) / VS);
                for (int vy = vy0; vy <= vy1; ++vy) {
                    uint8_t pal = voxels.get(vx, vy, vz);
                    if (!pal) continue;
                    uint8_t mat = destruction.materials().material[pal];
                    // hydrodynamic failure limits (Pa): glass / wood / plaster / furniture 12-18 kPa,
                    // brick 38 kPa, concrete 75 kPa, steel 180 kPa
                    float threshPa = 75000.0f;
                    if (mat == 4 || mat == 3) threshPa = 14000.0f;
                    else if (mat == 2) threshPa = 38000.0f;
                    else if (mat == 5) threshPa = 180000.0f;
                    else if (mat >= 16) threshPa = 12000.0f;
                    // the pressure at this height in the column (deeper = higher)
                    float depthHere = std::max(0.0f, bed + h - (vy + 0.5f) * VS);
                    float pHere = 0.5f * kRhoWater * spd2 + kRhoWater * kGravity * depthHere;
                    Vec3 hitP(hx, (vy + 0.5f) * VS, hz);
                    int rem = 0;
                    if (pHere >= threshPa) {
                        float power = std::clamp(pHere / 30000.0f, 0.7f, 3.2f);
                        float radius = std::clamp(0.6f + h * 0.25f, 0.75f, 2.2f);
                        rem = destruction.carve(hitP, radius, power, true);
                    } else if (pHere > 0.4f * threshPa) {
                        uint64_t key = ((uint64_t)(uint32_t)(vx + (1 << 20)) << 40) ^ ((uint64_t)(uint32_t)(vz + (1 << 20)) << 16) ^ (uint64_t)(uint16_t)vy;
                        float& wr = wear_[key];
                        wr += (pHere / threshPa - 0.4f) / 0.6f * tick * 0.8f;   // ~1.3 s at the limit, longer below
                        if (wr >= 1.0f) {
                            wr = 0;
                            rem = destruction.carve(hitP, 0.55f, 0.8f, true);
                            stats_.voxelsEroded += (uint64_t)std::max(rem, 0);
                        }
                    }
                    if (rem > 0) {
                        stats_.voxelsDamaged += (uint64_t)rem;
                        ++carvedThisFrame;
                    }
                    // a fast front against a wall: spray and foam, spaced out along the waterfront
                    if ((int)impacts_.size() < maxImpacts && spd > 2.5f && pHere > 9000.0f) {
                        bool near = false;
                        for (const WaterImpact& o : impacts_) near |= length(o.pos - hitP) < 6.0f;
                        if (!near) impacts_.push_back({Vec3(hx - ax * 0.3f, bed + h * 0.85f, hz - az * 0.3f), Vec2(u, v), pHere * 0.001f, rem});
                    }
                    break;
                }
            }
        }
        if (wear_.size() > 60000) wear_.clear();
    }
    stats_.maxPressureKPa = std::max(stats_.maxPressureKPa * 0.85f, peakP * 0.001f);
}

// Hydrodynamics on every dynamic rigid body in the water (building debris, furniture, props,
// wrecking balls...): buoyancy rho g V_submerged at the centre of buoyancy (the body's true
// volume from its collision shape), quadratic drag 1/2 rho Cd A |u-v| (u-v) on the submerged part
// applied below the centre of mass where it is only partly under (so a current tumbles it), and
// rotational damping. Concrete sinks and is shoved along the bottom, wood and furniture float
// and are swept down the flooded streets.
void WaterSim::applyFluidForces(float dt, Physics& physics) {
    stats_.bodiesInWater = stats_.bodiesFloating = 0;
    wetBodies_.clear();
    stats_.maxBuoyancyN = stats_.maxDragN = 0;
    if (dt <= 0 || stats_.wetCells == 0) return;
    auto& sys = physics.system();
    JPH::AABox box(JPH::Vec3(originX_, seaLevel_ - 60.0f, originZ_),
                   JPH::Vec3(originX_ + gridN_ * cellSizeM_, seaLevel_ + 80.0f, originZ_ + gridN_ * cellSizeM_));
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> hits;
    sys.GetBroadPhaseQuery().CollideAABox(box, hits, JPH::SpecifiedBroadPhaseLayerFilter(JPH::BroadPhaseLayer(1)),
                                          JPH::ObjectLayerFilter());
    struct Push { JPH::BodyID id; Vec3 fb, pb, fd, pd; float angDamp; };
    struct Splash { Vec2 pos; float disp; Vec2 vel; float kpa; bool emit; };
    std::vector<Splash> splashes;
    std::vector<Push> pushes;
    pushes.reserve(hits.mHits.size());
    const JPH::BodyLockInterfaceLocking& li = sys.GetBodyLockInterface();
    for (const JPH::BodyID& id : hits.mHits) {
        JPH::BodyLockRead lock(li, id);
        if (!lock.Succeeded()) continue;
        const JPH::Body& b = lock.GetBody();
        if (!b.IsDynamic()) continue;
        JPH::AABox wb = b.GetWorldSpaceBounds();
        Vec3 mn = fromJ(wb.mMin), mx = fromJ(wb.mMax);
        Vec3 com = fromJ(JPH::Vec3(b.GetCenterOfMassPosition()));
        if (depthAt(com.x, com.z) < 0.15f && depthAt(mn.x, mn.z) < 0.15f && depthAt(mx.x, mx.z) < 0.15f) continue;
        if (mn.y > surfaceYAt(com.x, com.z) + 0.05f) continue;
        float invM = b.GetMotionProperties()->GetInverseMass();
        if (invM <= 0) continue;
        float m = 1.0f / invM;
        float V = std::max(1e-4f, b.GetShape()->GetVolume());
        // Buoyancy, distributed: 4 x 4 x 4 cells through the body's own (rotated) bounds, each
        // carrying rho g V / 64 times the share of it under the local water surface, at its own
        // position. The centre of buoyancy moves as the body heels: real righting moments (a
        // light box floats flat, a log rolls) and the true draft.
        JPH::AABox lb = b.GetShape()->GetLocalBounds();
        JPH::RMat44 xf = b.GetCenterOfMassTransform() * JPH::Mat44::sTranslation(b.GetShape()->GetCenterOfMass());
        JPH::Vec3 lsz = lb.GetSize();
        const int n = 4;
        const float cellH = std::max(0.02f, (mx.y - mn.y) / n);
        float sub = 0;
        Vec3 cob, fb;
        for (int k = 0; k < n * n * n; ++k) {
            int ix = k % n, iy = (k / n) % n, iz = k / (n * n);
            JPH::Vec3 lp = lb.mMin + JPH::Vec3((ix + 0.5f) / n * lsz.GetX(), (iy + 0.5f) / n * lsz.GetY(), (iz + 0.5f) / n * lsz.GetZ());
            JPH::RVec3 wp = xf * lp;
            Vec3 p((float)wp.GetX(), (float)wp.GetY(), (float)wp.GetZ());
            float sy = surfaceSmooth(p.x, p.z);
            if (sy < -1e8f) continue;
            float s = std::clamp((sy - (p.y - 0.5f * cellH)) / cellH, 0.0f, 1.0f);
            if (s <= 0) continue;
            sub += s;
            cob = cob + p * s;
        }
        float f = sub / (n * n * n);   // submerged fraction
        if (f <= 0.001f) continue;
        wetBodies_.push_back(b.GetUserData());
        cob = cob / sub;
        fb = Vec3(0, kRhoWater * kGravity * V * f, 0);
        float surf = surfaceYAt(cob.x, cob.z);
        Vec3 vel = fromJ(b.GetLinearVelocity());
        Vec2 wv = velocityAt(cob.x, cob.z);
        Push pu;
        pu.id = id;
        pu.fb = fb;
        pu.pb = cob;
        // drag of the submerged part against the current, at the centre of buoyancy (below the
        // centre of mass when partly under: a current tumbles it)
        float wy = verticalVelocityAt(cob.x, cob.z, std::min(cob.y, surf));
        Vec3 rel(wv.x - vel.x, wy - vel.y, wv.y - vel.z);
        float rs = length(rel);
        float area = 1.15f * std::pow(V, 2.0f / 3.0f) * f;
        Vec3 fd = rel * (0.5f * kRhoWater * 1.05f * area * rs);
        float cap = m * rs / dt * 0.6f;   // never reverses the relative velocity within one step
        float fl = length(fd);
        if (fl > cap && fl > 0) fd = fd * (cap / fl);
        // heave damping of a body floating at the surface (the waves it radiates): critical,
        // c = 2 sqrt(k m), k = rho g A_waterplane, relative to the water's own vertical motion
        if (f > 0.02f && f < 0.98f) {
            float awp = std::pow(V, 2.0f / 3.0f);
            float c = 2.0f * std::sqrt(kRhoWater * kGravity * awp * m);
            float fz = -c * (vel.y - wy);
            float capz = m * std::fabs(vel.y - wy) / dt * 0.8f;
            fd.y += std::clamp(fz, -capz, capz);
        }
        pu.fd = fd;
        pu.pd = cob;
        // rotational drag: water resists a spinning body ~ omega^2 (plus a small linear part)
        float w = length(fromJ(b.GetAngularVelocity()));
        pu.angDamp = 1.0f - 1.0f / (1.0f + (0.8f + 1.5f * w) * f * dt);
        pushes.push_back(pu);
        ++stats_.bodiesInWater;
        if (m / V < kRhoWater) ++stats_.bodiesFloating;
        stats_.maxBuoyancyN = std::max(stats_.maxBuoyancyN, pu.fb.y);
        stats_.maxDragN = std::max(stats_.maxDragN, length(fd));
        if (f > 0.04f && (vel.y < -1.2f || rs > 2.2f)) {
            float disp = std::min(0.16f, (V * f) * std::clamp(std::max(-vel.y, rs * 0.35f), 0.4f, 10.0f) * dt * 0.07f);
            if (disp > 0.002f) {
                Splash sp;
                sp.pos = Vec2(cob.x, cob.z);
                sp.disp = disp;
                sp.vel = Vec2(vel.x, vel.z);
                sp.kpa = std::min(120.0f, 0.5f * kRhoWater * rs * rs * 0.001f);
                sp.emit = (vel.y < -2.4f && m > 120.0f && f < 0.85f);
                splashes.push_back(sp);
            }
        }
    }
    // impulses (force x dt): independent of how many physics sub-steps this frame takes
    auto& bi = physics.bi();
    for (const Push& pu : pushes) {
        bi.AddImpulse(pu.id, toJ(pu.fb * dt), toJR(pu.pb));
        bi.AddImpulse(pu.id, toJ(pu.fd * dt), toJR(pu.pd));
        bi.SetAngularVelocity(pu.id, bi.GetAngularVelocity(pu.id) * (1.0f - pu.angDamp));
    }
    // Simplified volume-conserving water displacement from plunging/moving bodies
    for (const Splash& sp : splashes) {
        int gx = (int)std::floor((sp.pos.x - originX_) / cellSizeM_);
        int gz = (int)std::floor((sp.pos.y - originZ_) / cellSizeM_);
        if (gx <= 1 || gx >= gridN_ - 2 || gz <= 1 || gz >= gridN_ - 2) continue;
        float& hc = impl_->state->water(gz, gx);
        float take = std::min(sp.disp, hc * 0.45f);
        if (take > 0.001f) {
            hc -= take;
            float q = take * 0.25f;
            impl_->state->water(gz, gx - 1) += q;
            impl_->state->water(gz, gx + 1) += q;
            impl_->state->water(gz - 1, gx) += q;
            impl_->state->water(gz + 1, gx) += q;
        }
        if (sp.emit && impacts_.size() < 24) {
            WaterImpact wi;
            wi.pos = Vec3(sp.pos.x, surfaceYAt(sp.pos.x, sp.pos.y), sp.pos.y);
            wi.flow = sp.vel;
            wi.pressureKPa = sp.kpa;
            wi.removed = 0;
            impacts_.push_back(wi);
        }
    }
}

void WaterSim::step(float dt, const Vec3& focus, const TerrainSystem& terrain,
                    VoxelWorld& voxels, Destruction& destruction, Physics& physics,
                    const Settings& settings) {
    if (!initialized_ || dt <= 1e-5f) return;
    impacts_.clear();
    lastFocus_ = focus;
    auto t0 = std::chrono::steady_clock::now();

    recenter(focus, terrain);
    bedSyncAccum_ += dt;
    if (bedSyncAccum_ >= 0.25f) {
        bedSyncAccum_ = 0.0f;
        syncBedHeights(terrain);
    }

    // Always advance 3D VoxelFluid (returns in 0.000 ms if player hasn't sprayed the Water Hose)
    voxelFluid_.step(dt, voxels, terrain);

    // Advance 4x4 km city-wide Macro Tsunami when active (returns in 0.000 ms if inactive)
    stepMacroTsunami(dt, terrain);

    // Fast early-out when completely dry inland (zero rain, zero surge, zero macro tsunami, zero puddles):
    if (rainIntensity_ <= 1e-4f && surgeTimeLeft_ <= 0.0f && macroActiveTime_ <= 0.0f && stats_.wetCells == 0) {
        bool anySubmerged = false;
        for (int z = 0; z < gridN_ && !anySubmerged; z += 4) {
            for (int x = 0; x < gridN_; x += 4) {
                if (impl_->state->terrain(z, x) < seaLevel_ + 0.6f) {
                    anySubmerged = true;
                    break;
                }
            }
        }
        if (!anySubmerged) {
            stats_.lastStepMs = 0.0f;
            return;
        }
    }

    applyOceanAndRain(dt, terrain);

    // Nest the 4x4 km city tsunami into the local 128x128 detail grid
    coupleMacroToLocal(dt);

    // Quality-scaled shallow-water substeps using verbatim upstream karhu::FluidSimulation
    const int wq = std::clamp(settings.video.waterQuality, 0, 3);
    if (couplingMode_ == 1) {
        // real time: the same wave speed as the city grid at any frame rate (Phase 10 ran 1-5
        // fixed sub-steps per frame); High / Ultra split it into twice as many smaller steps
        float units = kWaveCellsPerSecond / cellSizeM_ / 0.31f * std::min(dt, 0.1f);
        int n = std::max(1, (int)std::ceil(units)) * (wq >= 2 ? 2 : 1);
        for (int s = 0; s < n; ++s) impl_->fluid->simulateFlow(kKarhuSubstepDt * (double)(units / n));
        // Manning bed friction (n = 0.025, sand / asphalt): du/dt = -g n^2 u|u| / h^(4/3). It slows
        // thin, fast sheets (swash, rain run-off) and leaves deep water almost untouched.
        const float man = kGravity * 0.025f * 0.025f * std::min(dt, 0.1f);
        for (int z = 0; z < gridN_; ++z)
            for (int x = 0; x < gridN_; ++x) {
                float h = impl_->state->water(z, x);
                if (h < 0.005f) continue;
                Vec2 v = cellVelocity(z, x);
                float spd = std::sqrt(v.x * v.x + v.y * v.y);
                if (spd < 0.05f) continue;
                float k = 1.0f / (1.0f + man * spd / std::pow(std::max(h, 0.02f), 4.0f / 3.0f));
                impl_->fluid->lFlux(z, x) *= k;
                impl_->fluid->rFlux(z, x) *= k;
                impl_->fluid->tFlux(z, x) *= k;
                impl_->fluid->bFlux(z, x) *= k;
            }
    } else {
        const int substeps = (surgeTimeLeft_ > 0.0f) ? (wq >= 2 ? 5 : 4) : (wq >= 2 ? 2 : 1);
        for (int s = 0; s < substeps; ++s) impl_->fluid->simulateFlow(kKarhuSubstepDt);
    }
    // Permanent water: zero evaporation (water remains forever until /clear)
    impl_->fluid->computeSurfaceNormals();

    // Update diagnostics + sanitize any numerical edge cases
    int wet = 0;
    float vol = 0.0f, maxD = 0.0f, maxV = 0.0f;
    const float cellArea = cellSizeM_ * cellSizeM_;
    for (int z = 0; z < gridN_; ++z) {
        for (int x = 0; x < gridN_; ++x) {
            float& h = impl_->state->water(z, x);
            if (!std::isfinite(h) || h < 0.0f) h = 0.0f;
            if (h > 40.0f) h = 40.0f;
            if (h > 0.01f) {
                ++wet;
                vol += h * cellArea;
                if (h > maxD) maxD = h;
                if (!std::isfinite(impl_->fluid->uVel(z, x))) impl_->fluid->uVel(z, x) = 0.0f;
                if (!std::isfinite(impl_->fluid->vVel(z, x))) impl_->fluid->vVel(z, x) = 0.0f;
                Vec2 cv = cellVelocity(z, x);
                float u = cv.x, v = cv.y;
                float spd = std::sqrt(u * u + v * v);
                if (spd > maxV) maxV = spd;
            }
        }
    }

    applyHydrodynamicInteraction(dt, voxels, destruction, physics, settings);
    applyFluidForces(dt, physics);
    if (sand_) {
        sandErodeAccum_ += dt;
        if (sandErodeAccum_ >= 0.16f) {
            float edt = sandErodeAccum_;
            sandErodeAccum_ = 0.0f;
            int carved = 0;
            for (int z = 2; z < gridN_ - 2 && carved < 28; z += 2) {
                float wz = originZ_ + (z + 0.5f) * cellSizeM_;
                for (int x = 2; x < gridN_ - 2 && carved < 28; x += 2) {
                    float h = impl_->state->water(z, x);
                    if (h < 0.05f) continue;
                    Vec2 cv = cellVelocity(z, x);
                    float spd = std::sqrt(cv.x * cv.x + cv.y * cv.y);
                    if (spd < 1.15f) continue;
                    float wx = originX_ + (x + 0.5f) * cellSizeM_;
                    if (sand_->sandiness(wx, wz) < 0.20f) continue;
                    float cut = std::min(0.035f, (spd - 1.10f) * std::min(h, 1.5f) * edt * 0.018f);
                    if (cut > 0.0015f) {
                        sand_->erodeAt(wx, wz, 1.35f, cut);
                        ++carved;
                    }
                }
            }
        }
    }
    for (uint64_t ud : wetBodies_) destruction.markWet(ud);   // (afloat: not rubble settling)
    // remember the depths: next step's surface vertical velocity
    prevDepth_.resize((size_t)gridN_ * gridN_);
    for (int z = 0; z < gridN_; ++z)
        for (int x = 0; x < gridN_; ++x) prevDepth_[(size_t)z * gridN_ + x] = impl_->state->water(z, x);
    lastDt_ = dt;
    {
        float x0, z0, x1, z1;
        if (domain(x0, z0, x1, z1)) destruction.setHydroDomain(x0 + 2.0f, z0 + 2.0f, x1 - 2.0f, z1 - 2.0f);
    }

    auto t1 = std::chrono::steady_clock::now();
    stats_.wetCells = wet;
    stats_.totalVolumeM3 = vol;
    stats_.maxDepthM = maxD;
    stats_.maxSpeedMs = maxV;
    stats_.rainIntensity = rainIntensity_;
    stats_.surgeTimeLeft = surgeTimeLeft_;
    stats_.lastStepMs = (float)std::chrono::duration<double, std::milli>(t1 - t0).count();
}

float WaterSim::depthAt(float wx, float wz) const {
    if (!initialized_ || !centered_) return 0.0f;
    int x = (int)std::floor((wx - originX_) / cellSizeM_);
    int z = (int)std::floor((wz - originZ_) / cellSizeM_);
    if (x < 0 || x >= gridN_ || z < 0 || z >= gridN_) return 0.0f;
    return impl_->state->water(z, x);
}

Vec2 WaterSim::velocityAt(float wx, float wz) const {
    if (!initialized_ || !centered_) return Vec2(0.0f, 0.0f);
    int x = (int)std::floor((wx - originX_) / cellSizeM_);
    int z = (int)std::floor((wz - originZ_) / cellSizeM_);
    if (x < 0 || x >= gridN_ || z < 0 || z >= gridN_) return Vec2(0.0f, 0.0f);
    return cellVelocity(z, x);
}

float WaterSim::surfaceYAt(float wx, float wz) const {
    if (!initialized_ || !centered_) return seaLevel_;
    int x = (int)std::floor((wx - originX_) / cellSizeM_);
    int z = (int)std::floor((wz - originZ_) / cellSizeM_);
    if (x < 0 || x >= gridN_ || z < 0 || z >= gridN_) return seaLevel_;
    return impl_->state->terrain(z, x) + impl_->state->water(z, x);
}

float WaterSim::pressurePaAt(float wx, float wz) const {
    float h = depthAt(wx, wz);
    if (h <= 0.0f) return 0.0f;
    Vec2 v = velocityAt(wx, wz);
    return 0.5f * kRhoWater * (v.x * v.x + v.y * v.y) + kRhoWater * kGravity * h;
}

void WaterSim::buildRenderMesh(std::vector<WaterSimVertex>& outVerts, std::vector<uint32_t>& outIdx) const {
    outVerts.clear();
    outIdx.clear();
    if (!initialized_ || !hasRenderableWater()) return;

    const int N = gridN_;
    const float cs = cellSizeM_;

    // 1. Mark wet cells ONLY for active tsunamis/surges or deep inland hose/crater pools.
    //    Never emit the 1m grid mesh for coastal calm/storm water or shallow rain sheets on land.
    const bool tsunamiActive = (surgeTimeLeft_ > 0.0f) || stats_.macroTsunamiActive;
    std::vector<uint8_t> wet((size_t)N * N, 0);
    int wetCount = 0;
    for (int z = 1; z < N - 1; ++z) {
        for (int x = 1; x < N - 1; ++x) {
            float h = impl_->state->water(z, x);
            if (h < 0.015f) continue;
            float bed = impl_->state->terrain(z, x);
            float sy = bed + h;
            if (!tsunamiActive) {
                // Outside tsunami: skip coastal/beach cells and shallow films, EXCEPT real puddles inside eroded sand craters
                float wx = originX_ + (x + 0.5f) * cellSizeM_;
                float wz = originZ_ + (z + 0.5f) * cellSizeM_;
                bool inCrater = sand_ && sand_->offset(wx, wz) < -0.06f && h >= 0.04f;
                if (!inCrater && (bed < seaLevel_ + 0.85f || h < 0.18f)) continue;
            } else {
                // During tsunami: still skip flat undisturbed ocean cells far from the surge
                if (bed < seaLevel_ + 0.55f && sy <= seaLevel_ + 0.65f) continue;
            }
            wet[(size_t)z * N + x] = 1;
            ++wetCount;
        }
    }
    if (wetCount > 0) {

    // 2. Dilate by 1 cell (dry skirt) so the mesh never terminates on a hard square grid edge above ground.
    //    Dry skirt vertices dip below the terrain bed so the Z-buffer + ocean shader's smoothstep(0, 0.09, vdepth)
    //    carve a 100% organic, curved shoreline with zero square cutouts!
    std::vector<uint8_t> emit((size_t)N * N, 0);
    int emitCount = 0;
    for (int z = 1; z < N - 1; ++z) {
        for (int x = 1; x < N - 1; ++x) {
            bool anyWet = wet[(size_t)z * N + x] ||
                          wet[(size_t)(z - 1) * N + x] || wet[(size_t)(z + 1) * N + x] ||
                          wet[(size_t)z * N + (x - 1)] || wet[(size_t)z * N + (x + 1)] ||
                          wet[(size_t)(z - 1) * N + (x - 1)] || wet[(size_t)(z - 1) * N + (x + 1)] ||
                          wet[(size_t)(z + 1) * N + (x - 1)] || wet[(size_t)(z + 1) * N + (x + 1)];
            if (anyWet) {
                emit[(size_t)z * N + x] = 1;
                ++emitCount;
            }
        }
    }

    const int VN = N + 1;
    std::vector<int32_t> vertIdx((size_t)VN * VN, -1);
    std::vector<float> cornerY((size_t)VN * VN, 0.0f);
    std::vector<float> cornerBed((size_t)VN * VN, 0.0f);
    std::vector<float> cornerDepth((size_t)VN * VN, 0.0f);
    std::vector<float> cornerFoam((size_t)VN * VN, 0.0f);
    std::vector<uint8_t> cornerIsWet((size_t)VN * VN, 0);

    // 3. Compute corner heights: wet corners average wet neighbors; dry skirt corners dip cleanly below ground.
    for (int vz = 1; vz < N; ++vz) {
        for (int vx = 1; vx < N; ++vx) {
            bool needed = emit[(size_t)(vz - 1) * N + (vx - 1)] ||
                          emit[(size_t)(vz - 1) * N + vx] ||
                          emit[(size_t)vz * N + (vx - 1)] ||
                          emit[(size_t)vz * N + vx];
            if (!needed) continue;

            float sumWetY = 0.0f, sumD = 0.0f, sumSpd = 0.0f, sumBed = 0.0f;
            int wetCnt = 0;
            for (int dz = -1; dz <= 0; ++dz) {
                for (int dx = -1; dx <= 0; ++dx) {
                    int cx = vx + dx, cz = vz + dz;
                    float h = impl_->state->water(cz, cx);
                    float bed = impl_->state->terrain(cz, cx);
                    sumBed += bed;
                    if (h > 0.012f) {
                        sumWetY += bed + h;
                        sumD += h;
                        Vec2 cv = cellVelocity(cz, cx);
                        float u = cv.x, v = cv.y;
                        sumSpd += std::sqrt(u * u + v * v);
                        ++wetCnt;
                    }
                }
            }
            float avgBed = sumBed * 0.25f;
            size_t vi = (size_t)vz * VN + vx;
            cornerBed[vi] = avgBed;
            vertIdx[vi] = 0;

            if (wetCnt > 0) {
                float avgY = sumWetY / (float)wetCnt;
                float avgD = sumD / (float)wetCnt;
                float avgSpd = sumSpd / (float)wetCnt;
                // If partially bordered by dry cells, smoothly relax height so the contour curves naturally
                if (wetCnt < 4) {
                    float wFrac = (float)wetCnt * 0.25f;
                    avgY = avgBed - 0.10f * (1.0f - wFrac) + avgD * wFrac;
                }
                cornerY[vi] = avgY;
                cornerDepth[vi] = avgD * ((float)wetCnt * 0.25f);
                cornerFoam[vi] = std::clamp((avgSpd - 1.5f) * 0.28f, 0.0f, 1.2f);
                cornerIsWet[vi] = (wetCnt == 4) ? 2 : 1;
            } else {
                // Dry outer skirt vertex: sink below terrain so the water surface smoothly intersects the beach
                cornerY[vi] = avgBed - 0.22f;
                cornerDepth[vi] = 0.0f;
                cornerFoam[vi] = 0.0f;
                cornerIsWet[vi] = 0;
            }
        }
    }

    // 4. One-pass 3x3 Gaussian height smoothing on interior/shoreline vertices to eliminate any grid faceting
    std::vector<float> smoothY = cornerY;
    for (int vz = 2; vz < N - 1; ++vz) {
        for (int vx = 2; vx < N - 1; ++vx) {
            size_t vi = (size_t)vz * VN + vx;
            if (vertIdx[vi] < 0 || cornerIsWet[vi] == 0) continue;
            float acc = cornerY[vi] * 4.0f;
            float wSum = 4.0f;
            const int ox[4] = {-1, 1, 0, 0};
            const int oz[4] = {0, 0, -1, 1};
            for (int k = 0; k < 4; ++k) {
                size_t ni = (size_t)(vz + oz[k]) * VN + (vx + ox[k]);
                if (vertIdx[ni] >= 0) { acc += cornerY[ni] * 2.0f; wSum += 2.0f; }
            }
            const int dx[4] = {-1, 1, -1, 1};
            const int dz[4] = {-1, -1, 1, 1};
            for (int k = 0; k < 4; ++k) {
                size_t ni = (size_t)(vz + dz[k]) * VN + (vx + dx[k]);
                if (vertIdx[ni] >= 0) { acc += cornerY[ni]; wSum += 1.0f; }
            }
            smoothY[vi] = acc / wSum;
        }
    }
    cornerY.swap(smoothY);

    outVerts.reserve((size_t)emitCount * 2);
    outIdx.reserve((size_t)emitCount * 6);

    for (int vz = 1; vz < N; ++vz) {
        float wz = originZ_ + vz * cs;
        for (int vx = 1; vx < N; ++vx) {
            size_t vi = (size_t)vz * VN + vx;
            if (vertIdx[vi] < 0) continue;
            float wx = originX_ + vx * cs;
            float yc = cornerY[vi];
            float yL = (vx > 1 && vertIdx[vi - 1] >= 0) ? cornerY[vi - 1] : yc;
            float yR = (vx < N - 1 && vertIdx[vi + 1] >= 0) ? cornerY[vi + 1] : yc;
            float yD = (vz > 1 && vertIdx[vi - VN] >= 0) ? cornerY[vi - VN] : yc;
            float yU = (vz < N - 1 && vertIdx[vi + VN] >= 0) ? cornerY[vi + VN] : yc;
            Vec3 n = normalize(Vec3(yL - yR, 2.0f * cs, yD - yU));

            vertIdx[vi] = (int32_t)outVerts.size();
            outVerts.push_back({{wx, yc, wz}, {n.x, n.y, n.z}, {cornerFoam[vi], cornerDepth[vi]}});
        }
    }

    for (int z = 1; z < N - 1; ++z) {
        for (int x = 1; x < N - 1; ++x) {
            if (!emit[(size_t)z * N + x]) continue;
            int32_t i00 = vertIdx[(size_t)z * VN + x];
            int32_t i10 = vertIdx[(size_t)z * VN + (x + 1)];
            int32_t i11 = vertIdx[(size_t)(z + 1) * VN + (x + 1)];
            int32_t i01 = vertIdx[(size_t)(z + 1) * VN + x];
            if (i00 < 0 || i10 < 0 || i11 < 0 || i01 < 0) continue;
            outIdx.push_back((uint32_t)i00);
            outIdx.push_back((uint32_t)i10);
            outIdx.push_back((uint32_t)i11);
            outIdx.push_back((uint32_t)i00);
            outIdx.push_back((uint32_t)i11);
            outIdx.push_back((uint32_t)i01);
        }
    }
    } // end local high-res mesh

    // 5. Append Macro 4x4 km City-Wide Tsunami smooth mesh (skipping cells inside local 128x128 box)
    if (macroInitialized_ && stats_.macroWetCells > 0 && impl_->macroState) {
        const int MN = kMacroN;
        const float mcs = kMacroCellM;
        const float locMinX = originX_, locMaxX = originX_ + gridN_ * cellSizeM_;
        const float locMinZ = originZ_, locMaxZ = originZ_ + gridN_ * cellSizeM_;
        const int MVN = MN + 1;
        std::vector<uint8_t> mEmit((size_t)MN * MN, 0);
        int mEmitCnt = 0;
        for (int z = 1; z < MN - 1; ++z) {
            float wz = macroOriginZ_ + (z + 0.5f) * mcs;
            for (int x = 1; x < MN - 1; ++x) {
                float wx = macroOriginX_ + (x + 0.5f) * mcs;
                // Skip interior of local high-res grid to prevent overlap
                if (centered_ && wx > locMinX + 8.0f && wx < locMaxX - 8.0f &&
                    wz > locMinZ + 8.0f && wz < locMaxZ - 8.0f) continue;
                float h = impl_->macroState->water(z, x);
                if (h < 0.20f) continue;
                float bed = impl_->macroState->terrain(z, x);
                if (bed < seaLevel_ - 0.1f && (bed + h) <= seaLevel_ + 0.65f) continue;
                mEmit[(size_t)z * MN + x] = 1;
                ++mEmitCnt;
            }
        }
        if (mEmitCnt > 0) {
            std::vector<int32_t> mVIdx((size_t)MVN * MVN, -1);
            std::vector<float> mY((size_t)MVN * MVN, 0.0f);
            std::vector<float> mD((size_t)MVN * MVN, 0.0f);
            for (int vz = 1; vz < MN; ++vz) {
                for (int vx = 1; vx < MN; ++vx) {
                    bool need = mEmit[(size_t)(vz - 1) * MN + (vx - 1)] || mEmit[(size_t)(vz - 1) * MN + vx] ||
                                mEmit[(size_t)vz * MN + (vx - 1)] || mEmit[(size_t)vz * MN + vx];
                    if (!need) continue;
                    float sumY = 0.0f, sumD = 0.0f, sumBed = 0.0f;
                    int wc = 0;
                    for (int dz = -1; dz <= 0; ++dz) {
                        for (int dx = -1; dx <= 0; ++dx) {
                            float h = impl_->macroState->water(vz + dz, vx + dx);
                            float bed = impl_->macroState->terrain(vz + dz, vx + dx);
                            sumBed += bed;
                            if (h > 0.15f) { sumY += bed + h; sumD += h; ++wc; }
                        }
                    }
                    size_t vi = (size_t)vz * MVN + vx;
                    mVIdx[vi] = 0;
                    if (wc > 0) {
                        float wFrac = (float)wc * 0.25f;
                        mY[vi] = (wc == 4) ? (sumY * 0.25f) : (sumBed * 0.25f - 0.35f * (1.0f - wFrac) + (sumD / wc) * wFrac);
                        mD[vi] = (sumD / wc) * wFrac;
                    } else {
                        mY[vi] = sumBed * 0.25f - 0.45f;
                        mD[vi] = 0.0f;
                    }
                }
            }
            for (int vz = 1; vz < MN; ++vz) {
                float wz = macroOriginZ_ + vz * mcs;
                for (int vx = 1; vx < MN; ++vx) {
                    size_t vi = (size_t)vz * MVN + vx;
                    if (mVIdx[vi] < 0) continue;
                    float wx = macroOriginX_ + vx * mcs;
                    float yc = mY[vi];
                    float yL = (vx > 1 && mVIdx[vi - 1] >= 0) ? mY[vi - 1] : yc;
                    float yR = (vx < MN - 1 && mVIdx[vi + 1] >= 0) ? mY[vi + 1] : yc;
                    float yD = (vz > 1 && mVIdx[vi - MVN] >= 0) ? mY[vi - MVN] : yc;
                    float yU = (vz < MN - 1 && mVIdx[vi + MVN] >= 0) ? mY[vi + MVN] : yc;
                    Vec3 n = normalize(Vec3(yL - yR, 2.0f * mcs, yD - yU));
                    float foam = std::clamp(std::max(0.0f, yc - seaLevel_) * 0.05f, 0.0f, 0.55f);
                    mVIdx[vi] = (int32_t)outVerts.size();
                    outVerts.push_back({{wx, yc, wz}, {n.x, n.y, n.z}, {foam, mD[vi]}});
                }
            }
            for (int z = 1; z < MN - 1; ++z) {
                for (int x = 1; x < MN - 1; ++x) {
                    if (!mEmit[(size_t)z * MN + x]) continue;
                    int32_t i00 = mVIdx[(size_t)z * MVN + x];
                    int32_t i10 = mVIdx[(size_t)z * MVN + (x + 1)];
                    int32_t i11 = mVIdx[(size_t)(z + 1) * MVN + (x + 1)];
                    int32_t i01 = mVIdx[(size_t)(z + 1) * MVN + x];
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

    // 6. Append 3D VoxelFluid surface mesh (Water Hose pools, tanks, rooms, craters)
    voxelFluid_.appendRenderMesh(outVerts, outIdx);
}


void WaterSim::clearAll() {
    rainIntensity_ = 0.0f;
    surgeHeightM_ = 0.0f;
    surgeTimeLeft_ = 0.0f;
    macroActiveTime_ = 0.0f;
    voxelFluid_.clear();
    if (impl_ && impl_->state) {
        for (int z = 0; z < gridN_; ++z) {
            for (int x = 0; x < gridN_; ++x) {
                float bed = impl_->state->terrain(z, x);
                impl_->state->water(z, x) = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
                impl_->state->suspendedSediment(z, x) = 0.0f;
            }
        }
        if (impl_->fluid) impl_->fluid->computeSurfaceNormals();
    }
    if (impl_ && impl_->macroState && macroInitialized_) {
        for (int z = 0; z < kMacroN; ++z) {
            for (int x = 0; x < kMacroN; ++x) {
                float bed = impl_->macroState->terrain(z, x);
                impl_->macroState->water(z, x) = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
                impl_->macroState->suspendedSediment(z, x) = 0.0f;
            }
        }
    }
    stats_.wetCells = 0;
    stats_.totalVolumeM3 = 0.0f;
    stats_.maxDepthM = 0.0f;
    stats_.maxSpeedMs = 0.0f;
    stats_.rainIntensity = 0.0f;
    stats_.surgeTimeLeft = 0.0f;
    stats_.macroTsunamiActive = false;
    stats_.macroWetCells = 0;
    stats_.macroMaxDepthM = 0.0f;
}

bool WaterSim::saveState(const std::string& path) const {
    if (!initialized_) return false;
    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent, ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    const char magic[4] = {'A', 'G', 'W', 'T'};
    uint32_t ver = 1;
    f.write(magic, 4);
    f.write((const char*)&ver, 4);

    if (!voxelFluid_.saveToStream(f)) return false;

    uint8_t hasLocal = (centered_ && impl_ && impl_->state) ? 1 : 0;
    f.write((const char*)&hasLocal, 1);
    if (hasLocal) {
        f.write((const char*)&originX_, sizeof(float));
        f.write((const char*)&originZ_, sizeof(float));
        uint32_t gn = (uint32_t)gridN_;
        f.write((const char*)&gn, 4);
        std::vector<uint32_t> lIds;
        std::vector<float> lVals;
        for (int z = 0; z < gridN_; ++z) {
            for (int x = 0; x < gridN_; ++x) {
                float h = impl_->state->water(z, x);
                float bed = impl_->state->terrain(z, x);
                if (h > 0.01f && (bed >= seaLevel_ - 0.1f || bed + h > seaLevel_ + 0.15f)) {
                    lIds.push_back((uint32_t)(z * gridN_ + x));
                    lVals.push_back(h);
                }
            }
        }
        uint32_t lCnt = (uint32_t)lIds.size();
        f.write((const char*)&lCnt, 4);
        if (lCnt > 0) {
            f.write((const char*)lIds.data(), (std::streamsize)(lCnt * sizeof(uint32_t)));
            f.write((const char*)lVals.data(), (std::streamsize)(lCnt * sizeof(float)));
        }
    }

    uint8_t hasMacro = (macroInitialized_ && macroActiveTime_ > 0.0f && impl_ && impl_->macroState) ? 1 : 0;
    f.write((const char*)&hasMacro, 1);
    if (hasMacro) {
        std::vector<uint32_t> mIds;
        std::vector<float> mVals;
        for (int z = 0; z < kMacroN; ++z) {
            for (int x = 0; x < kMacroN; ++x) {
                float h = impl_->macroState->water(z, x);
                float bed = impl_->macroState->terrain(z, x);
                if (h > 0.10f && (bed >= seaLevel_ - 0.1f || bed + h > seaLevel_ + 0.35f)) {
                    mIds.push_back((uint32_t)(z * kMacroN + x));
                    mVals.push_back(h);
                }
            }
        }
        uint32_t mCnt = (uint32_t)mIds.size();
        f.write((const char*)&mCnt, 4);
        if (mCnt > 0) {
            f.write((const char*)mIds.data(), (std::streamsize)(mCnt * sizeof(uint32_t)));
            f.write((const char*)mVals.data(), (std::streamsize)(mCnt * sizeof(float)));
        }
    }
    // trailer (Phase 11): where the city grid was centred; older files simply end before it
    const char tag[4] = {'M', 'O', 'R', 'G'};
    f.write(tag, 4);
    f.write((const char*)&macroOriginX_, 4);
    f.write((const char*)&macroOriginZ_, 4);
    return (bool)f;
}

bool WaterSim::loadState(const std::string& path, const VoxelWorld& voxels, const TerrainSystem& terrain) {
    if (!initialized_) return false;
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    char magic[4] = {};
    uint32_t ver = 0;
    f.read(magic, 4);
    f.read((char*)&ver, 4);
    if (!f || std::string(magic, 4) != "AGWT" || ver != 1) return false;

    if (!voxelFluid_.loadFromStream(f, voxels, terrain)) return false;

    uint8_t hasLocal = 0;
    f.read((char*)&hasLocal, 1);
    if (f && hasLocal && impl_ && impl_->state) {
        float ox = 0.0f, oz = 0.0f;
        uint32_t gn = 0, lCnt = 0;
        f.read((char*)&ox, sizeof(float));
        f.read((char*)&oz, sizeof(float));
        f.read((char*)&gn, 4);
        f.read((char*)&lCnt, 4);
        if (f && (int)gn == gridN_ && lCnt <= (uint32_t)(gridN_ * gridN_)) {
            originX_ = ox;
            originZ_ = oz;
            centered_ = true;
            syncBedHeights(terrain);
            for (int z = 0; z < gridN_; ++z) {
                for (int x = 0; x < gridN_; ++x) {
                    float bed = impl_->state->terrain(z, x);
                    impl_->state->water(z, x) = (bed < seaLevel_) ? (seaLevel_ - bed) : 0.0f;
                }
            }
            if (lCnt > 0) {
                std::vector<uint32_t> lIds(lCnt);
                std::vector<float> lVals(lCnt);
                f.read((char*)lIds.data(), (std::streamsize)(lCnt * sizeof(uint32_t)));
                f.read((char*)lVals.data(), (std::streamsize)(lCnt * sizeof(float)));
                if (f) {
                    int wet = 0;
                    for (uint32_t k = 0; k < lCnt; ++k) {
                        uint32_t id = lIds[k];
                        if (id < (uint32_t)(gridN_ * gridN_) && std::isfinite(lVals[k])) {
                            int z = (int)(id / gridN_);
                            int x = (int)(id % gridN_);
                            impl_->state->water(z, x) = std::clamp(lVals[k], 0.0f, 40.0f);
                            ++wet;
                        }
                    }
                    stats_.wetCells = wet;
                    impl_->fluid->computeSurfaceNormals();
                }
            }
        }
    }

    uint8_t hasMacro = 0;
    f.read((char*)&hasMacro, 1);
    if (f && hasMacro) {
        uint32_t mCnt = 0;
        f.read((char*)&mCnt, 4);
        if (f && mCnt > 0 && mCnt <= (uint32_t)(kMacroN * kMacroN)) {
            std::vector<uint32_t> mIds(mCnt);
            std::vector<float> mVals(mCnt);
            f.read((char*)mIds.data(), (std::streamsize)(mCnt * sizeof(uint32_t)));
            f.read((char*)mVals.data(), (std::streamsize)(mCnt * sizeof(float)));
            bool ok = (bool)f;
            // the grid's centre (trailer); without it, the Phase 10 world-centred grid
            char tag[4] = {0, 0, 0, 0};
            float ox = -0.5f * kMacroN * kMacroCellM, oz = ox;
            if (f.read(tag, 4) && tag[0] == 'M' && tag[1] == 'O' && tag[2] == 'R' && tag[3] == 'G') {
                f.read((char*)&ox, 4);
                f.read((char*)&oz, 4);
                if (!f || !std::isfinite(ox) || !std::isfinite(oz)) ox = oz = -0.5f * kMacroN * kMacroCellM;
            }
            macroOriginX_ = ox;
            macroOriginZ_ = oz;
            macroInitialized_ = false;
            initMacroGrid(terrain);
            if (ok && impl_ && impl_->macroState) {
                int mw = 0;
                for (uint32_t k = 0; k < mCnt; ++k) {
                    uint32_t id = mIds[k];
                    if (id < (uint32_t)(kMacroN * kMacroN) && std::isfinite(mVals[k])) {
                        int z = (int)(id / kMacroN);
                        int x = (int)(id % kMacroN);
                        impl_->macroState->water(z, x) = std::clamp(mVals[k], 0.0f, 40.0f);
                        ++mw;
                    }
                }
                if (mw > 0) {
                    macroActiveTime_ = 10.0f;
                    stats_.macroTsunamiActive = true;
                    stats_.macroWetCells = mw;
                }
            }
        }
    }
    logf("water: restored persistent state from %s (hose=%d cells, local=%d, macro=%d)",
         path.c_str(), voxelFluid_.stats().activeCells, stats_.wetCells, stats_.macroWetCells);
    return true;
}

}  // namespace ag
