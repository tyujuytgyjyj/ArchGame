// Hybrid coastal flotsam & beach debris system:
// - Tier 1: Lightweight ring-buffered small debris (kelp, seaweed, driftwood, shells,
//   starfish, conch, weird sponge, rare plastic/buoy) that floats, washes ashore,
//   settles along the natural wrack line, drops into sand craters, and scatters on blasts.
// - Tier 2: Rare larger destructible VoxelBody flotsam (driftwood logs, tires, barrels,
//   crates, buoys) washed in by strong waves, storms, and tsunamis.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/Math.h"

namespace ag {

class Simulation;
class SandField;
struct FrameData;

class CoastalDebris {
public:
    static constexpr size_t kMaxSmall = 800;
    static constexpr size_t kMaxLarge = 25;

    void init(Simulation& sim);
    void clear();
    void step(float dt, float timeS, const Vec3& focus, Simulation& sim, SandField* sand);
    void emit(FrameData& f, const Vec3& camPos) const;

    void onBlast(const Vec3& center, float radius, float power);
    void onFootstep(float x, float z, float dirX, float dirZ, float speed);

    int activeSmallCount() const;
    int activeLargeCount() const { return (int)largeBodyIds_.size(); }

private:
    struct SmallItem {
        Vec3 p;
        Vec3 vel;
        float yaw = 0.0f;
        float tilt = 0.0f;
        float scale = 1.0f;
        float sink = 0.0f;
        float wet = 0.0f;
        float age = 0.0f;
        uint8_t type = 1;
        bool active = false;
    };

    void seedInitialShoreline(const Vec3& focus, Simulation& sim, SandField* sand, float timeS);
    void spawnSmallFromWave(const Vec3& focus, Simulation& sim, SandField* sand, float timeS, bool stormOrWave);
    void spawnLargeFromWave(const Vec3& focus, Simulation& sim, SandField* sand);
    int allocSmallSlot(const Vec3& focus);
    uint8_t pickSmallType(bool storm);

    std::array<SmallItem, kMaxSmall> small_{};
    size_t smallCursor_ = 0;
    std::vector<uint32_t> largeBodyIds_;

    bool initialized_ = false;
    bool seeded_ = false;
    float smallSpawnAccum_ = 0.0f;
    float largeSpawnAccum_ = 0.0f;
    uint32_t rngState_ = 0x51A7C0A5u;

    uint8_t palWood_ = 1;
    uint8_t palRubber_ = 1;
    uint8_t palRust_ = 1;
    uint8_t palPlastic_ = 1;
};

}  // namespace ag
