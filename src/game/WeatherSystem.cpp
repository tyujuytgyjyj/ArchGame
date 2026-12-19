#include "game/WeatherSystem.h"

#include <algorithm>
#include <cmath>

#include "audio/Audio.h"
#include "destruction/Destruction.h"
#include "game/Simulation.h"
#include "voxel/TerrainSystem.h"
#include "voxel/VoxelWorld.h"
#include "world/WorldData.h"

namespace ag {

namespace {
constexpr float kSpeedOfSound = 343.0f;   // m/s
constexpr float kCloudBase = 1250.0f;     // storm cloud base (m); the volumetric layer starts at 1400 m
float approach(float v, float target, float rate, float dt) { return v + (target - v) * (1.0f - std::exp(-rate * dt)); }
// one flash pulse: 8 ms rise, ~45 ms decay (return strokes re-light the same channel)
float pulseEnv(float x) {
    if (x < 0) return 0;
    if (x < 0.008f) return x / 0.008f;
    return std::exp(-(x - 0.008f) / 0.045f);
}
}  // namespace

const char* weatherStateName(WeatherState s) {
    switch (s) {
    case WeatherState::Clear: return "Clear";
    case WeatherState::Overcast: return "Overcast";
    case WeatherState::Drizzle: return "Drizzle";
    case WeatherState::Storm: return "Thunderstorm";
    case WeatherState::Clearing: return "Clearing";
    case WeatherState::Sunshower: return "Sunshower";
    case WeatherState::Count: break;
    }
    return "?";
}

float Bolt::brightness(float t) const {
    float b = 0;
    for (int i = 0; i < pulses; ++i) b += pulseA[i] * pulseEnv(t - pulseT[i]);
    // the channel keeps a faint glow between return strokes
    if (t >= 0 && t < life) b += 0.08f * (1.0f - t / life);
    return b;
}

void WeatherSystem::reset(uint32_t seed, float baseCoverage) {
    rng_ = Rng(seed ? seed : 0x57A7E);
    baseCoverage_ = baseCoverage;
    o_ = WeatherOutputs();
    cur_ = {baseCoverage, 0, 0, 4};
    tgt_ = cur_;
    held_ = false;
    forced_ = -1;
    bolts_.clear();
    strikes_.clear();
    strikeCount_ = 0;
    time_ = 0;
    // the first state is clear (the city loads under a calm sky), with a random length so storms
    // do not always come at the same minute
    enter(WeatherState::Clear, rng_.range(240.0f, 600.0f));
    o_.coverage = cur_.coverage;
}

WeatherSystem::Target WeatherSystem::targetFor(WeatherState s) const {
    switch (s) {
    case WeatherState::Clear: return {baseCoverage_, 0.0f, 0.0f, 4.0f};
    case WeatherState::Overcast: return {std::max(baseCoverage_, 0.74f), 0.25f, 0.0f, 7.0f};
    case WeatherState::Drizzle: return {std::max(baseCoverage_, 0.88f), 0.45f, 0.22f, 8.5f};
    case WeatherState::Storm: return {1.0f, 0.95f, 0.92f, 16.0f};
    case WeatherState::Clearing: return {std::max(baseCoverage_, 0.55f), 0.28f, 0.0f, 8.0f};
    // a shower cell passing in sunshine: little cloud, real rain, a light breeze
    case WeatherState::Sunshower: return {std::clamp(baseCoverage_, 0.18f, 0.32f), 0.0f, 0.55f, 5.5f};
    case WeatherState::Count: break;
    }
    return {baseCoverage_, 0, 0, 4};
}

void WeatherSystem::enter(WeatherState s, float lengthSeconds) {
    o_.state = s;
    o_.timeInState = 0;
    o_.stateLength = lengthSeconds;
    tgt_ = targetFor(s);
    if (s == WeatherState::Storm && !o_.manualStorm) tgt_.rain = rng_.range(0.78f, 1.0f);
    if (s == WeatherState::Sunshower) tgt_.rain = rng_.range(0.47f, 0.63f);
    rate_ = 1.0f / 70.0f;
}

// The natural cycle: mostly fair weather, sometimes clouds that pass, sometimes rain, now and
// then a thunderstorm that clears again.
void WeatherSystem::nextState() {
    float u = rng_.f01();
    switch (o_.state) {
    case WeatherState::Clear:
        if (u < 0.55f) enter(WeatherState::Overcast, rng_.range(150.0f, 330.0f));
        else if (u < 0.61f) enter(WeatherState::Sunshower, rng_.range(70.0f, 160.0f));   // rare
        else enter(WeatherState::Clear, rng_.range(300.0f, 720.0f));
        break;
    case WeatherState::Overcast:
        if (u < 0.6f) enter(WeatherState::Drizzle, rng_.range(120.0f, 300.0f));
        else enter(WeatherState::Clearing, rng_.range(100.0f, 200.0f));
        break;
    case WeatherState::Drizzle:
        if (u < 0.5f) enter(WeatherState::Storm, rng_.range(150.0f, 390.0f));
        else enter(WeatherState::Clearing, rng_.range(120.0f, 240.0f));
        break;
    case WeatherState::Storm: enter(WeatherState::Clearing, rng_.range(150.0f, 260.0f)); break;
    case WeatherState::Clearing:
        // the trailing shower of a passing front sometimes falls into the returning sunshine
        if (u < 0.12f) enter(WeatherState::Sunshower, rng_.range(60.0f, 120.0f));
        else enter(WeatherState::Clear, rng_.range(360.0f, 840.0f));
        break;
    case WeatherState::Sunshower: enter(WeatherState::Clear, rng_.range(360.0f, 840.0f)); break;
    case WeatherState::Count: break;
    }
}

void WeatherSystem::toggleStorm() {
    if (held_) return;
    if (!o_.manualStorm) {
        o_.manualStorm = true;
        forced_ = -1;
        enter(WeatherState::Storm, 1e9f);
        tgt_.rain = 1.0f;
        tgt_.storm = 1.0f;
        tgt_.wind = 18.0f;
        rate_ = 1.3f;                       // ~2 s to full strength
        strikeTimer_ = rng_.range(2.6f, 4.0f);
        forceStrikeSoon_ = true;
    } else {
        o_.manualStorm = false;
        enter(WeatherState::Clearing, rng_.range(150.0f, 240.0f));
        rate_ = 1.0f / 45.0f;              // clears gradually
    }
}

void WeatherSystem::forceRain(int level) {
    if (held_) return;
    o_.manualStorm = false;
    if (level <= 0) {
        forced_ = -1;
        enter(WeatherState::Clearing, rng_.range(120.0f, 200.0f));
        rate_ = 1.0f / 20.0f;
    } else if (level == 1) {
        forced_ = 1;
        enter(WeatherState::Drizzle, 1e9f);
        tgt_.rain = 0.35f;
        rate_ = 1.0f / 6.0f;
    } else {
        forced_ = 2;
        enter(WeatherState::Storm, 1e9f);
        tgt_.rain = 1.0f;
        rate_ = 1.0f / 6.0f;
    }
}

void WeatherSystem::toggleSunshower() {
    if (held_) return;
    o_.manualStorm = false;
    if (forced_ == 3) {
        forced_ = -1;
        enter(WeatherState::Clear, rng_.range(360.0f, 840.0f));
        rate_ = 1.0f / 12.0f;
        return;
    }
    forced_ = 3;
    enter(WeatherState::Sunshower, 1e9f);
    rate_ = 1.0f / 5.0f;   // the shower arrives within seconds, the sky stays open
}

void WeatherSystem::hold(WeatherState s, float coverage, float storm, float rain, float wetness) {
    held_ = true;
    o_.state = s;
    cur_ = {coverage, storm, rain, 4.0f + storm * 12.0f};
    tgt_ = cur_;
    o_.wetness = wetness;
    o_.puddles = wetness * 0.8f;
}

void WeatherSystem::release() {
    if (!held_) return;
    held_ = false;
    tgt_ = targetFor(o_.state);
}

bool WeatherSystem::requestStrike(const world::World* data, const Vec3* at) {
    if (cur_.storm < 0.3f) return false;
    spawnStrike(lastFocus_, data, at);
    return true;
}

void WeatherSystem::update(float dt, bool dynamic, float baseCoverage, const Vec3& focus, const world::World* data) {
    dt = std::clamp(dt, 0.0f, 0.25f);
    time_ += dt;
    lastFocus_ = focus;
    if (std::fabs(baseCoverage - baseCoverage_) > 1e-4f) {
        baseCoverage_ = baseCoverage;
        if (o_.state == WeatherState::Clear && !held_) tgt_ = targetFor(o_.state);
    }
    if (!held_) {
        o_.timeInState += dt;
        if (!dynamic && !o_.manualStorm && forced_ < 0) {
            // the cycle is off: the sky follows the Gameplay > Weather cloud cover; a storm that
            // was running clears away
            if (o_.state != WeatherState::Clear && o_.state != WeatherState::Clearing) enter(WeatherState::Clearing, 180.0f);
            if (o_.state == WeatherState::Clearing && o_.timeInState > o_.stateLength) enter(WeatherState::Clear, 1e9f);
        } else if (!o_.manualStorm && forced_ < 0 && o_.timeInState > o_.stateLength) {
            nextState();
        }
        // rain reacts faster than the cloud deck: showers start and stop within a minute or two
        float rainRate = rate_ * (tgt_.rain > cur_.rain ? 1.6f : 2.2f);
        cur_.coverage = approach(cur_.coverage, tgt_.coverage, rate_, dt);
        cur_.storm = approach(cur_.storm, tgt_.storm, rate_, dt);
        cur_.rain = approach(cur_.rain, tgt_.rain, std::max(rainRate, rate_), dt);
        cur_.wind = approach(cur_.wind, tgt_.wind, std::max(rate_, 1.0f / 30.0f), dt);
        // a storm never rains without its clouds: coverage leads. A sunshower is the exception:
        // its rain is decoupled from the (small) cloud cover and the sun stays out
        if (o_.state != WeatherState::Sunshower) cur_.rain = std::min(cur_.rain, std::max(0.0f, (cur_.coverage - 0.5f) * 2.2f));
        // surface water: wets within a minute of real rain, stays wet for many minutes after
        float wetTarget = std::min(1.0f, cur_.rain * 2.4f);
        if (o_.wetness < wetTarget) o_.wetness = approach(o_.wetness, wetTarget, 1.0f / 22.0f, dt);
        else o_.wetness = std::max(wetTarget, o_.wetness - dt / 720.0f);
        if (cur_.rain > 0.05f) o_.puddles = std::min(1.0f, o_.puddles + dt * std::pow(cur_.rain, 1.5f) / 150.0f);
        else o_.puddles = std::max(0.0f, o_.puddles - dt / 1500.0f);
        o_.puddles = std::min(o_.puddles, o_.wetness);
    }
    // wind: direction wanders slowly, storms gust
    if (rng_.f01() < dt / 40.0f) windAngleTarget_ = windAngle_ + rng_.range(-0.8f, 0.8f);
    windAngle_ = approach(windAngle_, windAngleTarget_, 1.0f / 25.0f, dt);
    gustPhase_ += dt;
    float gust = 0.5f + 0.5f * std::sin(gustPhase_ * 0.7f) * std::sin(gustPhase_ * 0.23f + 1.3f);
    o_.windDir = Vec2(std::cos(windAngle_), std::sin(windAngle_));
    o_.windSpeed = cur_.wind * (1.0f + cur_.storm * 0.45f * gust);
    o_.coverage = std::clamp(cur_.coverage, 0.0f, 1.0f);
    o_.storm = std::clamp(cur_.storm, 0.0f, 1.0f);
    o_.rain = std::clamp(cur_.rain, 0.0f, 1.0f);
    o_.rainMmH = o_.rain > 0.01f ? 0.4f + 75.0f * std::pow(o_.rain, 2.3f) : 0.0f;
    // rain falling while the sky is open: a light shower veil, no grey murk
    float open = 1.0f - std::clamp((o_.coverage - 0.35f) / 0.25f, 0.0f, 1.0f);
    o_.sunshower = std::clamp(o_.rain * 2.2f, 0.0f, 1.0f) * open * (1.0f - o_.storm);
    o_.fog = std::clamp(o_.rain * 0.8f + o_.storm * 0.2f, 0.0f, 1.0f) * (1.0f - 0.75f * o_.sunshower);

    // lightning: a Poisson process while the storm is mature
    bool active = o_.storm > 0.6f && o_.rain > 0.4f;
    if (active) {
        strikeTimer_ -= dt;
        if (strikeTimer_ <= 0) {
            spawnStrike(focus, data, nullptr);
            float rate = (1.0f / 9.0f) * o_.storm;
            strikeTimer_ = std::max(1.8f, -std::log(std::max(1e-4f, rng_.f01())) / rate);
            forceStrikeSoon_ = false;
        }
    } else if (!forceStrikeSoon_) {
        strikeTimer_ = rng_.range(3.0f, 8.0f);
    }
    // live bolts and the scene flash
    o_.flash = 0;
    float best = 0;
    for (Bolt& b : bolts_) {
        b.age += dt;
        float br = b.brightness(b.age);
        o_.flash += br;
        if (br > best) { best = br; o_.flashPos = b.cloud; }
    }
    bolts_.erase(std::remove_if(bolts_.begin(), bolts_.end(), [](const Bolt& b) { return b.age > b.life; }), bolts_.end());
}

void WeatherSystem::spawnStrike(const Vec3& focus, const world::World* data, const Vec3* forced) {
    StrikeEvent e;
    e.seed = rng_.next();
    Vec3 p;
    bool structure = false;
    if (forced) {
        p = *forced;
        structure = true;
    } else {
        // tall buildings attract the channel: 45 % of strikes pick a roof within 700 m, weighted
        // by height squared; otherwise open ground, sometimes close enough to feel it
        bool done = false;
        if (data && !data->buildings.empty() && rng_.f01() < 0.45f) {
            float total = 0;
            std::vector<std::pair<float, int>> cand;
            for (int i = 0; i < (int)data->buildings.size(); ++i) {
                const world::Building& b = data->buildings[i];
                float cx = (b.x0 + b.x1) * 0.5f, cz = (b.z0 + b.z1) * 0.5f;
                float d = std::hypot(cx - focus.x, cz - focus.z);
                if (d > 700.0f || d < 25.0f) continue;
                float h = std::max(0.0f, b.topY - b.baseY);
                float w = h * h + 1.0f;
                total += w;
                cand.push_back({w, i});
            }
            if (total > 0) {
                float pick = rng_.f01() * total;
                for (auto& c : cand) {
                    pick -= c.first;
                    if (pick > 0) continue;
                    const world::Building& b = data->buildings[c.second];
                    // the highest part is usually near the middle of the footprint
                    float fx = rng_.range(0.35f, 0.65f), fz = rng_.range(0.35f, 0.65f);
                    p = Vec3(b.x0 + (b.x1 - b.x0) * fx, b.topY, b.z0 + (b.z1 - b.z0) * fz);
                    structure = true;
                    done = true;
                    break;
                }
            }
        }
        if (!done) {
            float r = rng_.f01() < 0.12f ? rng_.range(60.0f, 200.0f) : 120.0f + std::sqrt(rng_.f01()) * 1400.0f;
            float a = rng_.range(0.0f, 2.0f * kPi);
            p = Vec3(focus.x + std::cos(a) * r, 0, focus.z + std::sin(a) * r);
            p.y = data ? data->terrain.heightAt(p.x, p.z) : 0.0f;
            if (data) p.y = std::max(p.y, data->terrain.seaLevel);
        }
    }
    e.point = p;
    e.onStructure = structure;
    float a = rng_.range(0.0f, 2.0f * kPi), off = rng_.range(80.0f, 340.0f);
    e.cloud = Vec3(p.x + std::cos(a) * off, kCloudBase + rng_.range(-80.0f, 120.0f), p.z + std::sin(a) * off);
    e.distance = length(p - focus);
    e.thunderDelay = e.distance / kSpeedOfSound;
    o_.lastStrikeDist = e.distance;
    strikes_.push_back(e);
    ++strikeCount_;

    Bolt b;
    b.point = p;
    b.cloud = e.cloud;
    b.pulses = rng_.f01() < 0.55f ? 3 : 2;
    // 2-3 return strokes within 0.15..0.35 s
    float span = rng_.range(0.15f, 0.35f);
    b.pulseT[0] = 0;
    b.pulseA[0] = 1.0f;
    if (b.pulses == 2) {
        b.pulseT[1] = span;
        b.pulseA[1] = rng_.range(0.55f, 0.9f);
    } else {
        b.pulseT[1] = span * rng_.range(0.35f, 0.6f);
        b.pulseA[1] = rng_.range(0.6f, 0.95f);
        b.pulseT[2] = span;
        b.pulseA[2] = rng_.range(0.4f, 0.75f);
    }
    b.life = b.pulseT[b.pulses - 1] + 0.32f;
    buildBolt(b, e.seed);
    bolts_.push_back(std::move(b));
    if (bolts_.size() > 4) bolts_.erase(bolts_.begin());
}

// Jagged, branching channel: recursive midpoint displacement of the stem (strongest near the
// cloud, where real leaders wander most), then forked branches that fade out.
void WeatherSystem::buildBolt(Bolt& b, uint32_t seed) {
    Rng r(seed ? seed : 1);
    auto channel = [&](const Vec3& a, const Vec3& z, int levels, float rough, std::vector<Vec3>& pts) {
        pts.clear();
        pts.push_back(a);
        pts.push_back(z);
        for (int l = 0; l < levels; ++l) {
            std::vector<Vec3> next;
            next.reserve(pts.size() * 2);
            for (size_t i = 0; i + 1 < pts.size(); ++i) {
                Vec3 p0 = pts[i], p1 = pts[i + 1];
                Vec3 d = p1 - p0;
                float len = length(d);
                Vec3 mid = (p0 + p1) * 0.5f;
                Vec3 off = r.unitSphere();
                off = off - d * (dot(off, d) / std::max(1e-3f, len * len));   // perpendicular
                mid = mid + off * (len * rough);
                next.push_back(p0);
                next.push_back(mid);
            }
            next.push_back(pts.back());
            pts.swap(next);
        }
    };
    std::vector<Vec3> stem;
    channel(b.cloud, b.point, 8, 0.2f, stem);
    for (size_t i = 0; i + 1 < stem.size(); ++i) {
        float t = (float)i / (float)(stem.size() - 1);
        b.segments.push_back({stem[i], stem[i + 1], 1.1f + 0.5f * (1.0f - t), 1.0f});
    }
    int branches = 4 + (int)(r.f01() * 4.0f);
    std::vector<Vec3> br;
    for (int k = 0; k < branches; ++k) {
        size_t at = (size_t)(r.range(0.05f, 0.7f) * (stem.size() - 1));
        Vec3 s = stem[at];
        Vec3 down = normalize(b.point - s);
        Vec3 side = normalize(Vec3(r.range(-1, 1), 0, r.range(-1, 1)) + Vec3(1e-3f, 0, 0));
        float len = length(b.point - s) * r.range(0.15f, 0.38f);
        Vec3 e = s + normalize(down * 0.75f + side * r.range(0.45f, 0.9f)) * len;
        channel(s, e, 6, 0.24f, br);
        float inten = r.range(0.35f, 0.7f);
        for (size_t i = 0; i + 1 < br.size(); ++i) {
            float t = (float)i / (float)(br.size() - 1);
            b.segments.push_back({br[i], br[i + 1], 0.55f * (1.0f - 0.7f * t), inten * (1.0f - 0.85f * t)});
        }
        // a twig off the branch
        if (br.size() > 8 && r.f01() < 0.6f) {
            Vec3 s2 = br[br.size() / 3];
            Vec3 e2 = s2 + normalize(down + Vec3(r.range(-1, 1), 0, r.range(-1, 1))) * len * 0.35f;
            std::vector<Vec3> tw;
            channel(s2, e2, 5, 0.26f, tw);
            for (size_t i = 0; i + 1 < tw.size(); ++i) {
                float t = (float)i / (float)(tw.size() - 1);
                b.segments.push_back({tw[i], tw[i + 1], 0.3f * (1.0f - 0.7f * t), inten * 0.6f * (1.0f - 0.9f * t)});
            }
        }
    }
}

StrikeResult applyStrike(Simulation& sim, const StrikeEvent& e) {
    StrikeResult res;
    VoxelWorld& V = sim.voxels();
    int vx = (int)std::floor(e.point.x / VS), vz = (int)std::floor(e.point.z / VS);
    if (!V.regionLoadedAtVoxel(vx, vz)) return res;
    res.loaded = true;
    Destruction& D = sim.destruction();
    // where exactly the channel lands: the first solid voxel below the predicted point
    VoxelHit h = V.raycast(e.point + Vec3(0, 40.0f, 0), Vec3(0, -1, 0), 120.0f);
    float ground = sim.terrain().height(e.point.x, e.point.z);
    Vec3 p = e.point;
    bool voxel = h.hit && h.point().y > ground + 0.2f;
    size_t burning0 = D.burning().size();
    if (voxel) {
        p = h.point() + Vec3(0, VS * 0.5f, 0);
        // a blown-out patch about 2 m across: spalled concrete, shattered tiles, splinters
        res.removed = D.carve(p, 1.05f, 1.5f, true);
    } else {
        p = Vec3(e.point.x, ground, e.point.z);
        // fulgurite pit and a scorched ring in the ground
        sim.terrain().crater(p, 1.6f, 0.35f);
    }
    D.ignite(p, 2.6f);
    res.ignited = D.burning().size() > burning0;
    return res;
}

uint32_t playThunder(Audio& audio, const StrikeEvent& e) {
    bool near = e.distance < 320.0f;
    Snd s = near ? SND_THUNDER_CRACK : SND_THUNDER_ROLL;
    // loud enough to be heard across the city; the mixer's distance low-pass darkens far thunder
    float vol = near ? 1.6f : std::clamp(1.7f - e.distance / 2600.0f, 0.55f, 1.4f);
    float pitch = near ? 1.0f : std::clamp(1.0f - e.distance / 9000.0f, 0.8f, 1.0f);
    return audio.playDelayed(s, e.point, vol, pitch, SndCat::Effects, near ? 120.0f : 500.0f, e.thunderDelay);
}

}  // namespace ag
