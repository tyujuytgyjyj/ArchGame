#pragma once
#include <cstdint>

#ifdef _WIN32
#  ifdef SINK_AERO_BUILD_DLL
#    define SINK_AERO_API extern "C" __declspec(dllexport)
#  else
#    define SINK_AERO_API extern "C" __declspec(dllimport)
#  endif
#else
#  define SINK_AERO_API extern "C"
#endif

struct SinkAeroState {
    float pos[3];     // SINK world meters (x=West/-East, y=Up, z=North)
    float vel[3];     // SINK world m/s
    float euler[3];   // roll (phi), pitch (theta), yaw/heading (psi) in radians
    float omega[3];   // body p, q, r in rad/s
    float tasMs;      // true airspeed m/s
    float alphaRad;   // angle of attack rad
    float betaRad;    // sideslip rad
    float gLoad;      // normal load factor (G)
    int   onGround;   // 1 if weight on wheels
    int   valid;      // 1 if step succeeded
};

typedef void* (*FnSinkAeroCreate)(const char* rootDir, const char* modelName,
                                  float x, float y, float z, float groundY,
                                  float yawRad, float initSpeedMs);
typedef void  (*FnSinkAeroSync)(void* handle, float x, float y, float z, float groundY,
                                float vx, float vy, float vz, float phi, float theta, float psi);
typedef int   (*FnSinkAeroStep)(void* handle, float dt,
                                float aileron, float elevator, float rudder,
                                float throttle, float flaps, int gearDown, float brake,
                                float groundY, SinkAeroState* out);
typedef void  (*FnSinkAeroDestroy)(void* handle);
