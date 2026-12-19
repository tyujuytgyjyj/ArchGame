// Weather: a natural random cycle (clear -> overcast -> drizzle -> storm -> clearing), the F2
// storm, surface wetness and puddles, wind, and interactive lightning (branching bolts, multi-
// pulse flashes, strikes that break and ignite voxels, thunder delayed by distance / 343 m/s).
//
// The system is pure simulation: it owns no renderer or audio objects. Game feeds it the focus
// point and the city's buildings, reads its outputs into the lighting / frame data, and applies
// the strike events it emits (applyStrike + playThunder below).
#pragma once

#include <cstdint>
#include <vector>

#include "core/Math.h"

namespace world { struct World; }

namespace ag {

class Audio;
class Simulation;

// Sunshower: rain falling from a mostly clear sky (a shower cell drifting past in sunshine).
enum class WeatherState : int { Clear, Overcast, Drizzle, Storm, Clearing, Sunshower, Count };
const char* weatherStateName(WeatherState s);

// One straight piece of a lightning channel (world space). Width in metres, intensity 0..1.
struct BoltSegment {
    Vec3 a, b;
    float width = 1.0f, intensity = 1.0f;
};

// A strike that happened this frame: the caller breaks / ignites voxels, spawns sparks and
// smoke and schedules the thunder.
struct StrikeEvent {
    Vec3 point;               // where the channel touched (roof top, mast, tree, ground)
    Vec3 cloud;               // where it left the cloud base
    float distance = 0;       // metres from the listener at the moment of the flash
    float thunderDelay = 0;   // seconds = distance / 343
    bool onStructure = false; // hit a building (true) or open ground
    uint32_t seed = 0;
};

// A bolt being displayed (the channel stays lit while its flash pulses decay).
struct Bolt {
    std::vector<BoltSegment> segments;
    Vec3 point, cloud;
    float age = 0, life = 0.6f;
    float pulseT[3] = {0, 0, 0}, pulseA[3] = {0, 0, 0};
    int pulses = 2;
    float brightness(float t) const;   // flash envelope at age t (0..~1.4)
};

struct WeatherOutputs {
    WeatherState state = WeatherState::Clear;
    float coverage = 0.3f;     // cloud cover 0..1
    float storm = 0;           // storm darkness 0..1 (black cumulonimbus, cold ambient)
    float rain = 0;            // rain intensity 0..1 (0.35 light rain, 1 violent storm)
    float rainMmH = 0;         // the same in mm/h
    float wetness = 0;         // surface water film 0..1 (rises with rain, dries over minutes)
    float puddles = 0;         // standing water 0..1 (fills slower, drains slower)
    float fog = 0;             // extra rain fog 0..1
    Vec2 windDir{1, 0};        // unit, ground level
    float windSpeed = 4;       // m/s at ground level (gusts included)
    float flash = 0;           // lightning flash right now 0..~1.4 (sum of the live bolts)
    Vec3 flashPos;             // the brightest bolt's cloud exit point
    float lastStrikeDist = -1; // metres, < 0 = no strike yet
    float timeInState = 0, stateLength = 0;
    bool manualStorm = false;  // F2 storm is active
    float sunshower = 0;       // rain falling in direct sunshine 0..1 (glints, golden wet streets, rainbow)
};

class WeatherSystem {
public:
    void reset(uint32_t seed, float baseCoverage);
    // dynamic: random cycle on; baseCoverage: the Gameplay > Weather cloud cover (used when the
    // cycle is off and as the clear-sky coverage); focus: listener / player; buildings for strike
    // targets (may be null).
    void update(float dt, bool dynamic, float baseCoverage, const Vec3& focus, const world::World* data);
    // F2: first press -> violent black storm in ~2 s; second press -> it clears gradually.
    void toggleStorm();
    // F10 / commands: 0 off (clears), 1 light rain, 2 storm.
    void forceRain(int level);
    // /sunshower: sunny sky with a real shower (rain ~0.45-0.65, cloud cover <= 0.35); again = stop.
    void toggleSunshower();
    bool sunshowerForced() const { return forced_ == 3; }
    // Menu director / tests: hold an exact look (no random changes) until released.
    void hold(WeatherState s, float coverage, float storm, float rain, float wetness);
    void release();
    bool held() const { return held_; }
    // Ask for a strike now (tests, menu cinematics). Returns false when no storm is active.
    bool requestStrike(const world::World* data, const Vec3* at = nullptr);

    const WeatherOutputs& out() const { return o_; }
    const std::vector<Bolt>& bolts() const { return bolts_; }
    std::vector<StrikeEvent>& strikes() { return strikes_; }   // consumed by the caller each frame
    uint64_t strikeCount() const { return strikeCount_; }

private:
    struct Target { float coverage, storm, rain, wind; };
    Target targetFor(WeatherState s) const;
    void enter(WeatherState s, float lengthSeconds);
    void nextState();
    void spawnStrike(const Vec3& focus, const world::World* data, const Vec3* forced);
    void buildBolt(Bolt& b, uint32_t seed);

    WeatherOutputs o_;
    Target cur_{0.3f, 0, 0, 4}, tgt_{0.3f, 0, 0, 4};
    float rate_ = 1.0f / 60.0f;      // approach rate of the look (1/s)
    float baseCoverage_ = 0.3f;
    bool held_ = false;
    int forced_ = -1;               // F10 level while forced, -1 = none
    float strikeTimer_ = 6.0f;
    float gustPhase_ = 0, windAngle_ = 0.4f, windAngleTarget_ = 0.4f;
    double time_ = 0;
    Vec3 lastFocus_;
    std::vector<Bolt> bolts_;
    std::vector<StrikeEvent> strikes_;
    uint64_t strikeCount_ = 0;
    bool forceStrikeSoon_ = false;
    Rng rng_{0x57A7E};
};

// Applies a strike to the world: a small crater / shattered spot where the channel touched
// (lightning is a few hundred megajoules spread over microseconds: it blows out a patch of
// concrete or roof, it does not level a building) and a fire at the point. Returns the number of
// voxels removed. Only acts where the voxels are loaded.
struct StrikeResult { int removed = 0; bool ignited = false; bool loaded = false; };
StrikeResult applyStrike(Simulation& sim, const StrikeEvent& e);

// Thunder: a sharp crack + boom for near strikes, a long rolling rumble for far ones, starting
// exactly e.thunderDelay seconds after the flash (sound travels at 343 m/s).
uint32_t playThunder(Audio& audio, const StrikeEvent& e);

}  // namespace ag
