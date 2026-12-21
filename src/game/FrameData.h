// Everything the renderer needs for one frame that is not owned by the
// simulation (which the renderer reads directly for chunks, bodies, terrain).
#pragma once

#include <vector>

#include "core/Math.h"
#include "fx/Particles.h"
#include "game/Props.h"
#include "game/WeatherSystem.h"

namespace ag {

struct SceneLighting {
    Vec3 sunDir{0.3f, 0.8f, 0.2f};        // towards the sun (or moon at night)
    Vec3 sunColor{3.0f, 2.9f, 2.7f};      // linear radiance
    Vec3 skyZenith{0.25f, 0.45f, 0.85f}, skyHorizon{0.7f, 0.8f, 0.95f};
    Vec3 ambientSky{0.35f, 0.45f, 0.6f}, ambientGround{0.25f, 0.22f, 0.18f};
    Vec3 fogColor{0.7f, 0.78f, 0.88f};
    float fogDensity = 0.0012f;
    float exposure = 1.0f;
    float night = 0.0f;                   // 0 day .. 1 night (window lights, stars)
    Vec3 trueSunDir{0.3f, 0.8f, 0.2f};   // the sun itself (for the sky), even at night
    Vec3 moonDir{-0.3f, -0.8f, -0.2f};
    float moonPhase = 0.8f;               // -1..1 (lit side orientation / fullness)
    float sunIntensity = 22.0f;           // radiance scale of the sky model
    float moonIntensity = 0.0f;
    float cloudCoverage = 0.45f;
    float hours = 12.0f;
    float cloudScale = 1.7f;              // cloud size multiplier
    float windX = 9.0f, windZ = 3.5f;     // cloud-level wind (m/s)
    float exposureMin = 0.35f, exposureMax = 6.0f, exposureKey = 0.22f;   // auto exposure limits (darker at night)
};

class SandField;
class VolumeSmoke;
class MeshBank;

// A light for the clustered lighting (street lamps, fires, aircraft lights, flashes).
// spotCos >= 1 means omni-directional; otherwise a cone around dir with that cosine.
struct LightSource {
    Vec3 p;
    float radius = 10;
    Vec3 color;            // linear, pre-multiplied by intensity
    float spotCos = 2;     // > 1: point light
    Vec3 dir{0, -1, 0};
};

// Small beach objects (shells, pebbles, seaweed, driftwood) as real meshes.
struct ScatterDraw {
    Vec3 p;
    float yaw;
    float scale;
    uint8_t type;          // 0..6 classic, 7..12 coastal flotsam (kelp, starfish, conch, bottle, buoy, sponge)
    float tilt;            // pressed / kicked state
    float sink;            // metres pressed into the sand
    float wet = 0.0f;      // 0..1 wave wetness (darkens & adds sheen)
};

// One part of an aircraft (procedural mesh id + world transform) and its tint.
struct MeshDraw {
    int mesh = -1;
    Mat4 model;
    Vec3 tint{1, 1, 1};
    float emissive = 0;    // > 0: glows (lights, afterburner)
    float alpha = 1;       // < 1: translucent (canopy glass, prop disc)
};

struct CubeInstance {
    Vec3 p;
    Quat q;
    Vec3 half;          // half extents (m)
    uint32_t color;     // RGBA8
    uint32_t flags;     // bit0 emissive
};

// What the renderer needs from the weather this frame.
struct WeatherFrame {
    float wetness = 0, rain = 0, storm = 0, flash = 0, puddles = 0;
    Vec3 flashPos;
    Vec2 wind;                          // ground wind (m/s), x and z
    float lens = 0;                     // rain on the lens 0..1
    float sunshower = 0;                // rain in direct sunshine 0..1 (glints, sheen)
    float rainbow = 0;                  // rainbow strength 0..1 (sun low enough, behind the viewer's back)
    std::vector<BoltSegment> bolts;     // intensity already multiplied by the flash envelope
};

struct FrameData {
    bool renderWorld = false;
    bool menuVideoBg = false;
    Mat4 view, proj, viewProj;
    Vec3 camPos, camFwd;
    float fovY = 1.2f, aspect = 1.7f, nearZ = 0.05f;
    float interp = 1.0f;
    double time = 0;
    float dt = 0.016f;
    SandField* sand = nullptr;
    const MeshBank* meshBank = nullptr;   // procedural meshes (uploaded once)            // deformable sand (the renderer mirrors it on the GPU)
    SceneLighting light;
    std::vector<CubeInstance> cubes;
    std::vector<ParticleInstance> particles;
    uint32_t additiveParticles = 0;
    uint32_t smokeParticles = 0;
    const VolumeSmoke* volumeSmoke = nullptr;   // 3D fluid smoke to ray-march this frame (null: none active)
    std::vector<DynLight> lights;         // short-lived lights (flashes, fires); also fed to the clusters
    std::vector<LightSource> lightSources; // persistent lights (street lamps, aircraft lights)
    std::vector<ScatterDraw> scatter;
    std::vector<MeshDraw> meshes;
    std::vector<PropDraw> props;
    std::vector<PropDraw> furniture;
    float flash = 0;           // full-screen white flash
    float vignette = 0;        // red damage vignette
    bool underwater = false;
    bool hasWater = true;
    bool pureVoxelTerrain = false;
    bool wireframe = false, showColliders = false, showChunkBounds = false;
    WeatherFrame weather;
    // collider boxes for the debug view (world-space OBBs)
    std::vector<CubeInstance> debugBoxes;
};

}  // namespace ag
