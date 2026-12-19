#define SINK_AERO_BUILD_DLL
#include "AeroApi.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

#include "FGFDMExec.h"
#include "initialization/FGInitialCondition.h"
#include "initialization/FGTrim.h"
#include "input_output/FGGroundCallback.h"
#include "models/FGAuxiliary.h"
#include "models/FGFCS.h"
#include "models/FGGroundReactions.h"
#include "models/FGInertial.h"
#include "models/FGLGear.h"
#include "models/FGPropagate.h"
#include "models/FGPropulsion.h"

namespace {

constexpr double kMToFt  = 3.280839895013123;
constexpr double kFtToM  = 0.3048;
constexpr double kEarthR = 6378137.0;

struct AeroInstance {
    std::unique_ptr<JSBSim::FGFDMExec> fdm;
    JSBSim::FGDefaultGroundCallback* ground = nullptr;
    double originX      = 0.0;
    double originZ      = 0.0;
    double cgBiasM      = 0.0;   // exact offset aligning SINK CG-on-wheels height to model resting CG height
    double restGearM    = 2.5;   // exact static resting CG height above terrain (m) from ground trim
    double restThetaRad = 0.0;   // exact static resting pitch (rad) on wheels (handles taildraggers like P-51D)
    bool   loaded       = false;
};

void setGroundElevationFt(AeroInstance* inst, double groundYFt) {
    if (!inst || !inst->ground) return;
    inst->ground->SetTerrainElevation(groundYFt);
}

void measureStaticGroundTrim(AeroInstance* inst, double groundYFt, double psiRad) {
    if (!inst || !inst->fdm) return;
    setGroundElevationFt(inst, groundYFt);
    auto ic = inst->fdm->GetIC();
    ic->SetTerrainElevationFtIC(groundYFt);
    ic->SetLatitudeRadIC(0.0);
    ic->SetLongitudeRadIC(0.0);
    ic->SetAltitudeAGLFtIC(12.0);
    ic->SetPsiRadIC(psiRad);
    ic->SetThetaRadIC(0.0);
    ic->SetPhiRadIC(0.0);
    ic->SetVtrueFpsIC(0.0);
    inst->fdm->RunIC();

    auto fcs = inst->fdm->GetFCS();
    fcs->SetGearCmd(1.0);
    fcs->SetLBrake(1.0);
    fcs->SetRBrake(1.0);
    fcs->SetCBrake(1.0);
    int nEng = (int)inst->fdm->GetPropulsion()->GetNumEngines();
    for (int i = 0; i < nEng; ++i) {
        fcs->SetThrottleCmd(i, 0.0);
        fcs->SetMixtureCmd(i, 1.0);
    }

    bool trimmed = false;
    try {
        JSBSim::FGTrim trim(inst->fdm.get(), JSBSim::tGround);
        trimmed = trim.DoTrim();
    } catch (...) {
        trimmed = false;
    }

    auto prop = inst->fdm->GetPropagate();
    double aglM = prop->GetDistanceAGL() * kFtToM;
    if (trimmed && aglM > 0.5 && aglM < 12.0) {
        inst->restGearM    = aglM;
        inst->restThetaRad = std::clamp(prop->GetEuler(JSBSim::FGJSBBase::eTht), -0.35, 0.35);
    } else {
        // Fallback: compute maximum downward gear offset from structural/body gear locations
        auto gr = inst->fdm->GetGroundReactions();
        double maxDropFt = 0.0;
        if (gr) {
            int n = gr->GetNumGearUnits();
            for (int i = 0; i < n; ++i) {
                auto g = gr->GetGearUnit(i);
                if (!g || !g->IsBogey()) continue;
                double zFt = std::fabs(g->GetBodyLocation()(3));
                if (zFt > maxDropFt) maxDropFt = zFt;
            }
        }
        inst->restGearM    = (maxDropFt > 1.5) ? (maxDropFt * kFtToM) : 2.5;
        inst->restThetaRad = 0.0;
    }
}

void fillState(AeroInstance* inst, SinkAeroState* out) {
    if (!inst || !inst->loaded || !out) return;
    auto prop = inst->fdm->GetPropagate();
    auto aux  = inst->fdm->GetAuxiliary();
    auto gr   = inst->fdm->GetGroundReactions();

    // SINK world: +Z = North, -X = East (right wing when facing +Z), +Y = Up!
    double lat  = prop->GetGeodLatitudeRad();
    double lon  = prop->GetLongitude();
    double altM = prop->GetGeodeticAltitude() * kFtToM;
    out->pos[0] = (float)(inst->originX - lon * kEarthR);
    out->pos[1] = (float)(altM + inst->cgBiasM);
    out->pos[2] = (float)(inst->originZ + lat * kEarthR);

    // Velocity: NED (ft/s) -> SINK (x=-East, y=-Down, z=+North) in m/s
    out->vel[0] = (float)(-prop->GetVel(JSBSim::FGJSBBase::eEast) * kFtToM);
    out->vel[1] = (float)(-prop->GetVel(JSBSim::FGJSBBase::eDown) * kFtToM);
    out->vel[2] = (float)( prop->GetVel(JSBSim::FGJSBBase::eNorth) * kFtToM);

    // Euler angles (rad): phi (roll), theta (pitch), psi (heading clockwise from North)
    out->euler[0] = (float)prop->GetEuler(JSBSim::FGJSBBase::ePhi);
    out->euler[1] = (float)prop->GetEuler(JSBSim::FGJSBBase::eTht);
    out->euler[2] = (float)prop->GetEuler(JSBSim::FGJSBBase::ePsi);

    out->omega[0] = (float)prop->GetPQR(JSBSim::FGJSBBase::eP);
    out->omega[1] = (float)prop->GetPQR(JSBSim::FGJSBBase::eQ);
    out->omega[2] = (float)prop->GetPQR(JSBSim::FGJSBBase::eR);

    out->tasMs    = (float)(aux->GetVt() * kFtToM);
    out->alphaRad = (float)aux->Getalpha();
    out->betaRad  = (float)aux->Getbeta();
    out->gLoad    = (float)aux->GetNlf();

    int wow = 0;
    if (gr) {
        int n = gr->GetNumGearUnits();
        for (int i = 0; i < n; ++i) {
            if (gr->GetGearUnit(i)->GetWOW()) { wow = 1; break; }
        }
    }
    out->onGround = wow;
    out->valid = 1;
}

}  // namespace

SINK_AERO_API void* sink_aero_create(const char* rootDir, const char* modelName,
                                     float x, float y, float z, float groundY,
                                     float yawRad, float initSpeedMs) {
    if (!rootDir || !modelName) return nullptr;
    auto* inst = new AeroInstance();
    inst->fdm = std::make_unique<JSBSim::FGFDMExec>();
    inst->fdm->SetDebugLevel(0);
    inst->originX = (double)x;
    inst->originZ = (double)z;

    SGPath root(rootDir);
    inst->fdm->SetRootDir(root);
    inst->fdm->SetAircraftPath(SGPath("aircraft"));
    inst->fdm->SetEnginePath(SGPath("engine"));
    inst->fdm->SetSystemsPath(SGPath("systems"));

    if (!inst->fdm->LoadModel(modelName)) {
        delete inst;
        return nullptr;
    }

    inst->fdm->Setdt(1.0 / 120.0);
    auto inertial = inst->fdm->GetInertial();
    auto* gc = new JSBSim::FGDefaultGroundCallback(inertial->GetSemimajor(), inertial->GetSemiminor());
    inst->ground = gc;
    inertial->SetGroundCallback(gc);
    double groundYFt = (double)groundY * kMToFt;
    // Use JSBSim's built-in WGS84 FGDefaultGroundCallback (proper ellipsoid!) + ground trim
    measureStaticGroundTrim(inst, groundYFt, (double)(-yawRad));

    double sinkAgl = std::max(0.5, (double)y - (double)groundY);
    bool onGroundInit = (initSpeedMs < 5.0f && sinkAgl < 8.0);
    inst->cgBiasM = onGroundInit ? (sinkAgl - inst->restGearM) : 0.0;

    setGroundElevationFt(inst, groundYFt);
    auto ic = inst->fdm->GetIC();
    ic->SetTerrainElevationFtIC(groundYFt);
    ic->SetLatitudeRadIC(0.0);
    ic->SetLongitudeRadIC(0.0);
    if (onGroundInit) {
        ic->SetAltitudeAGLFtIC(inst->restGearM * kMToFt);
        ic->SetThetaRadIC(inst->restThetaRad);
    } else {
        double startAltM = std::max((double)groundY + inst->restGearM, (double)y - inst->cgBiasM);
        ic->SetAltitudeASLFtIC(startAltM * kMToFt);
        ic->SetThetaRadIC(0.0);
    }
    ic->SetPsiRadIC((double)(-yawRad));
    ic->SetPhiRadIC(0.0);
    ic->SetVtrueFpsIC(std::max(0.0, (double)initSpeedMs) * kMToFt);

    if (!inst->fdm->RunIC()) {
        delete inst;
        return nullptr;
    }
    inst->fdm->GetPropulsion()->InitRunning(-1);
    if (onGroundInit) {
        try {
            JSBSim::FGTrim trim(inst->fdm.get(), JSBSim::tGround);
            trim.DoTrim();
        } catch (...) {}
    }
    inst->loaded = true;
    return inst;
}

SINK_AERO_API void sink_aero_sync(void* handle, float x, float y, float z, float groundY,
                                  float vx, float vy, float vz, float phi, float theta, float psi) {
    auto* inst = static_cast<AeroInstance*>(handle);
    if (!inst || !inst->loaded) return;
    inst->originX = (double)x;
    inst->originZ = (double)z;

    double groundYFt = (double)groundY * kMToFt;
    setGroundElevationFt(inst, groundYFt);

    double sinkAgl = (double)y - (double)groundY;
    double spd = std::sqrt((double)vx * vx + (double)vy * vy + (double)vz * vz);
    bool onGroundSync = (spd < 5.0 && sinkAgl < 8.0);
    if (onGroundSync) {
        inst->cgBiasM = sinkAgl - inst->restGearM;
    }

    auto ic = inst->fdm->GetIC();
    ic->SetTerrainElevationFtIC(groundYFt);
    ic->SetLatitudeRadIC(0.0);
    ic->SetLongitudeRadIC(0.0);
    if (onGroundSync) {
        ic->SetAltitudeAGLFtIC(inst->restGearM * kMToFt);
        ic->SetPhiRadIC(0.0);
        ic->SetThetaRadIC(inst->restThetaRad);
        ic->SetPsiRadIC((double)(-psi));
        ic->SetVNorthFpsIC(0.0);
        ic->SetVEastFpsIC(0.0);
        ic->SetVDownFpsIC(0.0);
    } else {
        double altM = std::max((double)groundY + inst->restGearM, (double)y - inst->cgBiasM);
        ic->SetAltitudeASLFtIC(altM * kMToFt);
        ic->SetPhiRadIC((double)phi);
        ic->SetThetaRadIC((double)theta);
        ic->SetPsiRadIC((double)(-psi));
        // SINK vel -> NED vel (North = +vz, East = -vx, Down = -vy)
        ic->SetVNorthFpsIC((double)vz * kMToFt);
        ic->SetVEastFpsIC((double)(-vx) * kMToFt);
        ic->SetVDownFpsIC((double)(-vy) * kMToFt);
    }
    inst->fdm->RunIC();
    inst->fdm->GetPropulsion()->InitRunning(-1);
    if (onGroundSync) {
        auto fcs = inst->fdm->GetFCS();
        fcs->SetGearCmd(1.0);
        fcs->SetLBrake(1.0);
        fcs->SetRBrake(1.0);
        fcs->SetCBrake(1.0);
        int nEng = (int)inst->fdm->GetPropulsion()->GetNumEngines();
        for (int i = 0; i < nEng; ++i) {
            fcs->SetThrottleCmd(i, 0.0);
            fcs->SetMixtureCmd(i, 1.0);
        }
        try {
            JSBSim::FGTrim trim(inst->fdm.get(), JSBSim::tGround);
            trim.DoTrim();
        } catch (...) {}
    }
}

SINK_AERO_API int sink_aero_step(void* handle, float dt,
                                 float aileron, float elevator, float rudder,
                                 float throttle, float flaps, int gearDown, float brake,
                                 float groundY, SinkAeroState* out) {
    auto* inst = static_cast<AeroInstance*>(handle);
    if (!inst || !inst->loaded || !out) return 0;

    setGroundElevationFt(inst, (double)groundY * kMToFt);
    auto fcs = inst->fdm->GetFCS();
    fcs->SetDaCmd(std::clamp((double)aileron, -1.0, 1.0));
    fcs->SetDeCmd(std::clamp((double)elevator, -1.0, 1.0));
    fcs->SetDrCmd(std::clamp((double)rudder, -1.0, 1.0));
    fcs->SetDfCmd(std::clamp((double)flaps, 0.0, 1.0));
    fcs->SetGearCmd(gearDown ? 1.0 : 0.0);

    double thr = std::clamp((double)throttle, 0.0, 1.0);
    // Hold solid parking brake when idle on ground so aircraft NEVER creeps or floats!
    double brk = std::clamp((double)brake, 0.0, 1.0);
    if (thr < 0.03) brk = std::max(brk, 0.90);
    fcs->SetLBrake(brk);
    fcs->SetRBrake(brk);
    fcs->SetCBrake(brk);

    int nEng = (int)inst->fdm->GetPropulsion()->GetNumEngines();
    for (int i = 0; i < nEng; ++i) {
        fcs->SetThrottleCmd(i, thr);
        fcs->SetMixtureCmd(i, 1.0);
    }

    double stepDt = inst->fdm->GetDeltaT();
    int steps = std::clamp((int)std::lround((double)dt / stepDt), 1, 8);
    for (int s = 0; s < steps; ++s) {
        if (!inst->fdm->Run()) {
            out->valid = 0;
            return 0;
        }
    }
    fillState(inst, out);
    return 1;
}

SINK_AERO_API void sink_aero_destroy(void* handle) {
    auto* inst = static_cast<AeroInstance*>(handle);
    delete inst;
}
