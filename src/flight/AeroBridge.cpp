#include "flight/AeroBridge.h"

#include <algorithm>
#include <cctype>
#include "core/Log.h"

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif

namespace ag::flight {

AeroModule& AeroModule::instance() {
    static AeroModule mod;
    return mod;
}

bool AeroModule::load() {
    if (tried_) return loaded_;
    tried_ = true;
#ifdef _WIN32
    HMODULE mod = LoadLibraryA("sink_aero.dll");
    if (!mod) mod = LoadLibraryA("bin/sink_aero.dll");
    if (!mod) {
        logf("AeroModule: sink_aero.dll not found — using built-in flight dynamics.");
        return false;
    }
    dll_ = (void*)mod;
    fnCreate_  = reinterpret_cast<FnSinkAeroCreate>(reinterpret_cast<void*>(GetProcAddress(mod, "sink_aero_create")));
    fnSync_    = reinterpret_cast<FnSinkAeroSync>(reinterpret_cast<void*>(GetProcAddress(mod, "sink_aero_sync")));
    fnStep_    = reinterpret_cast<FnSinkAeroStep>(reinterpret_cast<void*>(GetProcAddress(mod, "sink_aero_step")));
    fnDestroy_ = reinterpret_cast<FnSinkAeroDestroy>(reinterpret_cast<void*>(GetProcAddress(mod, "sink_aero_destroy")));
    if (fnCreate_ && fnSync_ && fnStep_ && fnDestroy_) {
        loaded_ = true;
        logf("AeroModule: loaded sink_aero.dll successfully.");
    } else {
        logf("AeroModule: sink_aero.dll missing required exports.");
        FreeLibrary(mod);
        dll_ = nullptr;
    }
#endif
    return loaded_;
}

void* AeroModule::create(const char* rootDir, const char* modelName,
                         float x, float y, float z, float groundY,
                         float yawRad, float initSpeedMs) const {
    if (!loaded_ || !fnCreate_) return nullptr;
    return fnCreate_(rootDir, modelName, x, y, z, groundY, yawRad, initSpeedMs);
}

void AeroModule::sync(void* handle, float x, float y, float z, float groundY,
                      float vx, float vy, float vz, float phi, float theta, float psi) const {
    if (!loaded_ || !fnSync_ || !handle) return;
    fnSync_(handle, x, y, z, groundY, vx, vy, vz, phi, theta, psi);
}

bool AeroModule::step(void* handle, float dt,
                      float aileron, float elevator, float rudder,
                      float throttle, float flaps, bool gearDown, float brake,
                      float groundY, SinkAeroState& out) const {
    if (!loaded_ || !fnStep_ || !handle) return false;
    return fnStep_(handle, dt, aileron, elevator, rudder, throttle, flaps, gearDown ? 1 : 0, brake, groundY, &out) != 0;
}

void AeroModule::destroy(void* handle) const {
    if (!loaded_ || !fnDestroy_ || !handle) return;
    fnDestroy_(handle);
}

const char* AeroModule::profileForAircraft(const std::string& acName) {
    std::string lo = acName;
    std::transform(lo.begin(), lo.end(), lo.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (lo.find("f-16") != std::string::npos || lo.find("f16") != std::string::npos) return "f16";
    if (lo.find("p-51") != std::string::npos || lo.find("p51") != std::string::npos || lo.find("mustang") != std::string::npos) return "p51d";
    if (lo.find("b-52") != std::string::npos || lo.find("b52") != std::string::npos) return "B747";
    return "f16";
}

}  // namespace ag::flight
