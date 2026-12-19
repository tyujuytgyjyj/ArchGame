#pragma once
#include <string>
#include "flight/AeroApi.h"
#include "core/Math.h"

namespace ag::flight {

// Runtime dynamic loader for standalone sink_aero.dll (keeps archgame.exe lean & modular)
class AeroModule {
public:
    static AeroModule& instance();
    bool load();
    bool available() const { return loaded_; }

    void* create(const char* rootDir, const char* modelName,
                 float x, float y, float z, float groundY,
                 float yawRad, float initSpeedMs) const;
    void sync(void* handle, float x, float y, float z, float groundY,
              float vx, float vy, float vz, float phi, float theta, float psi) const;
    bool step(void* handle, float dt,
              float aileron, float elevator, float rudder,
              float throttle, float flaps, bool gearDown, float brake,
              float groundY, SinkAeroState& out) const;
    void destroy(void* handle) const;

    static const char* profileForAircraft(const std::string& acName);

private:
    bool tried_ = false;
    bool loaded_ = false;
    void* dll_ = nullptr;
    FnSinkAeroCreate  fnCreate_  = nullptr;
    FnSinkAeroSync    fnSync_    = nullptr;
    FnSinkAeroStep    fnStep_    = nullptr;
    FnSinkAeroDestroy fnDestroy_ = nullptr;
};

}  // namespace ag::flight
