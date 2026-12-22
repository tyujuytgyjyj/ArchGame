#include "game/PortEntities.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include "core/Log.h"
#include "game/Props.h"
#include "game/Script.h"
#include "physics/Physics.h"
#include "voxel/TerrainSystem.h"
#include "world/PrefabLoader.h"
#include "world/WorldData.h"

namespace ag {
namespace {

constexpr float kGravity = 9.81f;

// ------------------------------------------------ minimal JSON helper for rig.json
struct RJVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<RJVal> arr;
    std::vector<std::pair<std::string, RJVal>> obj;
    const RJVal* get(const char* k) const {
        if (type != Obj) return nullptr;
        for (const auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    Vec3 toVec3(Vec3 def = Vec3()) const {
        if (type != Arr || arr.size() < 3) return def;
        return Vec3((float)arr[0].n, (float)arr[1].n, (float)arr[2].n);
    }
};

struct RJParser {
    const std::string& s;
    size_t i = 0;
    void ws() { while (i < s.size() && (unsigned char)s[i] <= ' ') ++i; }
    bool str(std::string& o) {
        if (i >= s.size() || s[i] != '"') return false;
        ++i; o.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\' && i < s.size()) o.push_back(s[i++]);
            else o.push_back(c);
        }
        return false;
    }
    bool val(RJVal& o, int d = 0) {
        if (d > 16) return false;
        ws();
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '{') {
            ++i; o.type = RJVal::Obj; ws();
            if (i < s.size() && s[i] == '}') { ++i; return true; }
            while (true) {
                ws(); std::string k; if (!str(k)) return false;
                ws(); if (i >= s.size() || s[i++] != ':') return false;
                RJVal v; if (!val(v, d + 1)) return false;
                o.obj.emplace_back(std::move(k), std::move(v));
                ws(); if (i >= s.size()) return false;
                if (s[i] == '}') { ++i; return true; }
                if (s[i++] != ',') return false;
            }
        }
        if (c == '[') {
            ++i; o.type = RJVal::Arr; ws();
            if (i < s.size() && s[i] == ']') { ++i; return true; }
            while (true) {
                RJVal v; if (!val(v, d + 1)) return false;
                o.arr.push_back(std::move(v));
                ws(); if (i >= s.size()) return false;
                if (s[i] == ']') { ++i; return true; }
                if (s[i++] != ',') return false;
            }
        }
        if (c == '"') { o.type = RJVal::Str; return str(o.s); }
        if (s.compare(i, 4, "true") == 0) { o.type = RJVal::Bool; o.b = true; i += 4; return true; }
        if (s.compare(i, 5, "false") == 0) { o.type = RJVal::Bool; o.b = false; i += 5; return true; }
        if (s.compare(i, 4, "null") == 0) { o.type = RJVal::Null; i += 4; return true; }
        if (c == '-' || std::isdigit((unsigned char)c)) {
            o.type = RJVal::Num;
            const char* st = s.c_str() + i;
            char* en = nullptr;
            o.n = std::strtod(st, &en);
            if (en == st) return false;
            i = (size_t)(en - s.c_str());
            return true;
        }
        return false;
    }
};

PortEntityKind classifyAsset(const std::string& nm, PortEntity& proto) {
    // Giant STS/RTG cranes, ships, and trains remain strictly STATIC.
    if (nm.rfind("semi_tractor", 0) == 0) {
        proto.enterRange = 7.0f; proto.maxSpeed = 16.0f; proto.accel = 9.5f; proto.turnRate = 1.4f;
        proto.chaseDist = 11.5f; proto.chaseHeight = 3.2f;
        proto.halfLength = 3.4f; proto.halfWidth = 1.35f;
        proto.exitLocalOffset = Vec3(-3.3f, 0.25f, 0.5f);
        proto.hitchPos = Vec3(0.0f, 1.22f, -1.72f);
        return PortEntityKind::Truck;
    }
    if (nm.rfind("flatbed_truck", 0) == 0) {
        proto.enterRange = 7.5f; proto.maxSpeed = 14.5f; proto.accel = 8.0f; proto.turnRate = 1.25f;
        proto.chaseDist = 13.0f; proto.chaseHeight = 3.4f;
        proto.halfLength = 4.6f; proto.halfWidth = 1.4f;
        proto.exitLocalOffset = Vec3(-3.5f, 0.25f, 0.8f);
        return PortEntityKind::Truck;
    }
    if (nm.rfind("chassis_trailer", 0) == 0) {
        proto.enterRange = 0.0f;
        proto.halfLength = 6.0f; proto.halfWidth = 1.3f;
        proto.exitLocalOffset = Vec3(-3.0f, 0.25f, 0.0f);
        proto.kingpinPos = Vec3(0.0f, 0.78f, 5.25f);
        return PortEntityKind::Trailer;
    }
    if (nm.rfind("man_tgx_trailer", 0) == 0) {
        proto.enterRange = 0.0f;
        proto.halfLength = 7.65f; proto.halfWidth = 1.40f;
        proto.exitLocalOffset = Vec3(-3.0f, 0.25f, 0.0f);
        proto.kingpinPos = Vec3(0.0f, 1.25f, 6.20f);
        return PortEntityKind::Trailer;
    }
    if (nm.rfind("forklift_big", 0) == 0) {
        proto.enterRange = 7.0f; proto.maxSpeed = 9.5f; proto.accel = 7.5f; proto.turnRate = 1.65f;
        proto.chaseDist = 9.5f; proto.chaseHeight = 2.8f;
        proto.halfLength = 2.75f; proto.halfWidth = 1.60f;
        proto.exitLocalOffset = Vec3(-2.6f, 0.25f, 0.0f);
        proto.maxLiftVolM3 = 68.0f;  // heavy port forklift: cargo, 20ft containers, cars, light trailers & semi cabs
        return PortEntityKind::Forklift;
    }
    if (nm.rfind("telehandler", 0) == 0) {
        proto.enterRange = 6.5f; proto.maxSpeed = 11.0f; proto.accel = 8.0f; proto.turnRate = 1.85f;
        proto.chaseDist = 8.2f; proto.chaseHeight = 2.4f;
        proto.halfLength = 2.0f; proto.halfWidth = 0.95f;
        proto.exitLocalOffset = Vec3(-2.2f, 0.25f, 0.0f);
        proto.maxLiftVolM3 = 22.0f;  // light-medium cargo with extended boom reach
        return PortEntityKind::Forklift;
    }
    if (nm.rfind("forklift", 0) == 0) {
        proto.enterRange = 6.0f; proto.maxSpeed = 9.5f; proto.accel = 8.5f; proto.turnRate = 2.0f;
        proto.chaseDist = 7.5f; proto.chaseHeight = 2.2f;
        proto.halfLength = 1.9f; proto.halfWidth = 0.85f;
        proto.exitLocalOffset = Vec3(-2.3f, 0.25f, 0.0f);
        proto.maxLiftVolM3 = 18.0f;
        return PortEntityKind::Forklift;
    }
    if (nm.rfind("reach_stacker", 0) == 0) {
        proto.enterRange = 8.0f; proto.maxSpeed = 10.5f; proto.accel = 6.5f; proto.turnRate = 1.55f;
        proto.chaseDist = 13.5f; proto.chaseHeight = 3.8f;
        proto.halfLength = 4.4f; proto.halfWidth = 1.9f;
        proto.exitLocalOffset = Vec3(-3.8f, 0.25f, 0.0f);
        return PortEntityKind::ReachStacker;
    }
    return PortEntityKind::None;
}

bool isLiftKind(PortEntityKind k) {
    return k == PortEntityKind::Forklift || k == PortEntityKind::ReachStacker;
}

Vec3 forwardFromYaw(float yaw) { return Vec3(std::sin(yaw), 0.0f, std::cos(yaw)); }

float wrapAngle(float a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

Quat vehicleRotation(const PortEntity& e) {
    return Quat::axisAngle(Vec3(0, 1, 0), e.yaw) *
           Quat::axisAngle(Vec3(1, 0, 0), e.pitch) *
           Quat::axisAngle(Vec3(0, 0, 1), e.roll);
}

const char* fallbackTitle(PortEntityKind k) {
    switch (k) {
        case PortEntityKind::Truck: return "Port Truck";
        case PortEntityKind::Trailer: return "Container Trailer";
        case PortEntityKind::Forklift: return "Forklift";
        case PortEntityKind::ReachStacker: return "Reach Stacker";
        default: return "";
    }
}

void syncEntityTransform(PortEntity& e, float oldX, float oldZ, world::World& w, Props& props, Physics& physics) {
    if (e.propIndex >= w.props.size()) return;
    world::PropInstance& pi = w.props[e.propIndex];
    float chYOff = pi.y - (e.propIndex < w.props.size() ? 0.0f : 0.0f);
    // Preserve exact chassis elevation offset relative to ground contact (stored when rig swapped)
    pi.x = e.basePos.x;
    pi.y = e.basePos.y + (e.hasRig ? e.chassisYOffset : 0.0f);
    pi.z = e.basePos.z;
    (void)chYOff;
    pi.yaw = e.yaw;
    props.setInstanceTransform(e.propIndex, e.basePos, vehicleRotation(e), e.hasRig ? e.chassisYOffset : 0.0f, physics);
    props.moveInstance(e.propIndex, oldX, oldZ, e.basePos.x, e.basePos.y, e.basePos.z, e.yaw, physics);
}

uint16_t loadPartTemplate(world::World& w, std::unordered_map<std::string, std::pair<uint16_t, float>>& cache,
                          const std::string& fullPath, const std::string& label, Vec3& outPivotVox, float& outVs) {
    auto it = cache.find(fullPath);
    if (it != cache.end()) {
        const auto& t = w.propTemplates[it->second.first];
        outPivotVox = Vec3(t.pivotX, it->second.second, t.pivotZ);
        outVs = t.voxelSize;
        return it->second.first;
    }
    world::PropTemplate tmpl;
    float py = 0.0f;
    std::string err;
    if (!world::loadAgvoxFile(fullPath, label, tmpl, py, err)) {
        logf("port_rigs: failed loading %s: %s", fullPath.c_str(), err.c_str());
        return 0xFFFF;
    }
    if (w.propTemplates.size() >= 65535u) return 0xFFFF;
    uint16_t tid = (uint16_t)w.propTemplates.size();
    outPivotVox = Vec3(tmpl.pivotX, py, tmpl.pivotZ);
    outVs = tmpl.voxelSize;
    w.propTemplates.push_back(std::move(tmpl));
    cache.emplace(fullPath, std::make_pair(tid, py));
    return tid;
}

}  // namespace

void PortEntities::clear() {
    entities_.clear();
    fallingProps_.clear();
    activeIdx_ = -1;
}

void PortEntities::prepareRigs(world::World& w) {
    clear();
    std::unordered_map<std::string, std::pair<uint16_t, float>> partCache;
    std::error_code ec;
    int rigsLoaded = 0;

    // Deterministically spawn ONE independent MAN TGX Trailer on the port road (exact clear parking bay, zero overlap!)
    {
        bool hasManTrailer = false;
        int refIdx = -1;
        for (uint32_t i = 0; i < w.props.size(); ++i) {
            const auto& pr = w.props[i];
            if (pr.templateId >= w.propTemplates.size()) continue;
            const std::string& nm = w.propTemplates[pr.templateId].name;
            if (nm.rfind("man_tgx_trailer", 0) == 0) { hasManTrailer = true; break; }
            if (refIdx < 0 && (nm.rfind("semi_tractor", 0) == 0 || nm.rfind("chassis_trailer", 0) == 0)) refIdx = (int)i;
        }
        const std::filesystem::path manTrFile = std::filesystem::path("data") / "vehicles" / "man_tgx_trailer" / "chassis.agvox";
        if (!hasManTrailer && refIdx >= 0 && std::filesystem::is_regular_file(manTrFile, ec)) {
            Vec3 pv; float vs = 0.10f;
            uint16_t tid = loadPartTemplate(w, partCache, manTrFile.string(), "man_tgx_trailer", pv, vs);
            if (tid != 0xFFFF) {
                const auto& ref = w.props[refIdx];
                const float yaw = ref.yaw;
                const Vec3 fwd(std::sin(yaw), 0.0f, std::cos(yaw));
                const Vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
                const float tHx = 1.45f, tHz = 7.75f;
                const float rc = std::fabs(std::cos(yaw)), rs = std::fabs(std::sin(yaw));
                const float wHx = tHx * rc + tHz * rs;
                const float wHz = tHx * rs + tHz * rc;

                struct Slot { float lat, lng; };
                static const Slot kSlots[] = {
                    {  5.5f, -10.5f }, {  5.5f,   0.0f }, { -5.5f, -10.5f }, { -5.5f,   0.0f },
                    {  9.5f, -10.5f }, { -9.5f, -10.5f }, {  0.0f, -18.0f }, {  0.0f,  18.0f },
                    {  5.5f, -21.0f }, { -5.5f, -21.0f }, { 14.0f,   0.0f }, {-14.0f,   0.0f },
                };
                float spawnX = ref.x + right.x * 5.5f - fwd.x * 10.5f;
                float spawnZ = ref.z + right.z * 5.5f - fwd.z * 10.5f;
                for (const Slot& sl : kSlots) {
                    const float cx = ref.x + right.x * sl.lat + fwd.x * sl.lng;
                    const float cz = ref.z + right.z * sl.lat + fwd.z * sl.lng;
                    bool overlap = false;
                    for (const auto& op : w.props) {
                        if (op.templateId >= w.propTemplates.size()) continue;
                        const auto& ot = w.propTemplates[op.templateId];
                        if (ot.name.rfind("sts_gantry_crane", 0) == 0 || ot.name.rfind("rtg_crane", 0) == 0) continue;
                        const float lx = (float)ot.sx * 0.5f * ot.voxelSize;
                        const float lz = (float)ot.sz * 0.5f * ot.voxelSize;
                        const float oc = std::fabs(std::cos(op.yaw)), os = std::fabs(std::sin(op.yaw));
                        const float oHx = lx * oc + lz * os;
                        const float oHz = lx * os + lz * oc;
                        if (std::fabs(cx - op.x) < (wHx + oHx + 0.45f) &&
                            std::fabs(cz - op.z) < (wHz + oHz + 0.45f)) {
                            overlap = true;
                            break;
                        }
                    }
                    if (!overlap) { spawnX = cx; spawnZ = cz; break; }
                }
                world::PropInstance inst{};
                inst.templateId = tid;
                inst.x = spawnX;
                inst.y = ref.y;
                inst.z = spawnZ;
                inst.yaw = yaw;
                w.props.push_back(inst);
                logf("port_rigs: spawned independent man_tgx_trailer at (%.2f, %.2f, %.2f) yaw=%.2f", spawnX, ref.y, spawnZ, yaw);
            }
        }
    }

    // Deterministically spawn ONE forklift_big and ONE telehandler in clear, non-overlapping yard bays.
    {
        auto spawnUtilityLift = [&](const char* assetName, float hx, float hz, float initLat, float initLng) {
            bool exists = false;
            int refIdx = -1;
            for (uint32_t i = 0; i < w.props.size(); ++i) {
                const auto& pr = w.props[i];
                if (pr.templateId >= w.propTemplates.size()) continue;
                const std::string& nm = w.propTemplates[pr.templateId].name;
                if (nm.rfind(assetName, 0) == 0) { exists = true; break; }
                if (refIdx < 0 && (nm.rfind("semi_tractor", 0) == 0 || nm.rfind("reach_stacker", 0) == 0 || nm.rfind("forklift", 0) == 0)) {
                    refIdx = (int)i;
                }
            }
            if (exists || refIdx < 0) return;
            const std::filesystem::path chFile = std::filesystem::path("data") / "vehicles" / assetName / "chassis.agvox";
            if (!std::filesystem::is_regular_file(chFile, ec)) return;
            Vec3 pv; float vs = 0.10f;
            uint16_t tid = loadPartTemplate(w, partCache, chFile.string(), assetName, pv, vs);
            if (tid == 0xFFFF) return;

            const auto& ref = w.props[refIdx];
            const float yaw = ref.yaw;
            const Vec3 fwd(std::sin(yaw), 0.0f, std::cos(yaw));
            const Vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw));
            const float rc = std::fabs(std::cos(yaw)), rs = std::fabs(std::sin(yaw));
            const float wHx = hx * rc + hz * rs;
            const float wHz = hx * rs + hz * rc;

            struct Slot { float lat, lng; };
            const Slot kSlots[] = {
                { initLat,        initLng        },
                { initLat + 5.0f, initLng        },
                { initLat - 5.0f, initLng        },
                { initLat,        initLng + 8.0f },
                { initLat,        initLng - 8.0f },
                { initLat + 8.0f, initLng + 8.0f },
                { initLat - 8.0f, initLng + 8.0f },
                { initLat + 8.0f, initLng - 8.0f },
                { initLat - 8.0f, initLng - 8.0f },
                {  12.0f,  12.0f }, { -12.0f,  12.0f },
                {  12.0f, -12.0f }, { -12.0f, -12.0f },
                {  18.0f,   0.0f }, { -18.0f,   0.0f },
            };

            bool found = false;
            float spawnX = ref.x + right.x * initLat + fwd.x * initLng;
            float spawnZ = ref.z + right.z * initLat + fwd.z * initLng;
            for (const Slot& sl : kSlots) {
                const float cx = ref.x + right.x * sl.lat + fwd.x * sl.lng;
                const float cz = ref.z + right.z * sl.lat + fwd.z * sl.lng;
                bool overlap = false;
                for (const auto& op : w.props) {
                    if (op.templateId >= w.propTemplates.size()) continue;
                    const auto& ot = w.propTemplates[op.templateId];
                    if (ot.name.rfind("sts_gantry_crane", 0) == 0 || ot.name.rfind("rtg_crane", 0) == 0) continue;
                    const float lx = (float)ot.sx * 0.5f * ot.voxelSize;
                    const float lz = (float)ot.sz * 0.5f * ot.voxelSize;
                    const float oc = std::fabs(std::cos(op.yaw)), os = std::fabs(std::sin(op.yaw));
                    const float oHx = lx * oc + lz * os;
                    const float oHz = lx * os + lz * oc;
                    if (std::fabs(cx - op.x) < (wHx + oHx + 0.65f) &&
                        std::fabs(cz - op.z) < (wHz + oHz + 0.65f)) {
                        overlap = true;
                        break;
                    }
                }
                if (!overlap) { spawnX = cx; spawnZ = cz; found = true; break; }
            }
            if (!found) {
                logf("port_rigs: no clear bay found for %s, skipping spawn to avoid overlap", assetName);
                return;
            }
            world::PropInstance inst{};
            inst.templateId = tid;
            inst.x = spawnX;
            inst.y = ref.y;
            inst.z = spawnZ;
            inst.yaw = yaw;
            w.props.push_back(inst);
            logf("port_rigs: spawned %s at (%.2f, %.2f, %.2f) yaw=%.2f", assetName, spawnX, ref.y, spawnZ, yaw);
        };

        // Replace legacy red forklift in-place with yellow forklift_big (no duplicate).
        // Telehandler removed per user request.
        bool replacedLegacy = false;
        for (uint32_t i = 0; i < w.props.size(); ++i) {
            auto& pr = w.props[i];
            if (pr.templateId >= w.propTemplates.size()) continue;
            const std::string& nm = w.propTemplates[pr.templateId].name;
            if (nm.rfind("forklift", 0) == 0 && nm.rfind("forklift_big", 0) != 0) {
                const std::filesystem::path fbFile = std::filesystem::path("data") / "vehicles" / "forklift_big" / "chassis.agvox";
                if (std::filesystem::is_regular_file(fbFile, ec)) {
                    Vec3 pv; float vs = 0.10f;
                    uint16_t fbTid = loadPartTemplate(w, partCache, fbFile.string(), "forklift_big", pv, vs);
                    if (fbTid != 0xFFFF) {
                        pr.templateId = fbTid;
                        replacedLegacy = true;
                        logf("port_rigs: replaced legacy red forklift[%u] with yellow forklift_big", i);
                    }
                }
            }
        }
        if (!replacedLegacy) {
            spawnUtilityLift("forklift_big", 1.65f, 2.85f, -7.5f, 9.5f);
        }
    }

    // Phase 18: Swap red-box tugboat -> SHORT Heavy Cargo Ship (48.5m)
    //           and green-box crane barge -> LONG Heavy Cargo Ship (62.7m, cleared 24m from MSG ship!)
    // Both remain strictly non-drivable StaticProps (100% destructible by rockets/C4/blasts!)
    {
        const std::filesystem::path shortShipFile = std::filesystem::path("data") / "ships" / "cargo_ship_short.agvox";
        const std::filesystem::path longShipFile  = std::filesystem::path("data") / "ships" / "cargo_ship_long.agvox";
        uint16_t shortTid = 0xFFFF, longTid = 0xFFFF;
        Vec3 tmpPv; float tmpVs = 0.10f;
        if (std::filesystem::is_regular_file(shortShipFile, ec))
            shortTid = loadPartTemplate(w, partCache, shortShipFile.string(), "cargo_ship_short", tmpPv, tmpVs);
        if (std::filesystem::is_regular_file(longShipFile, ec))
            longTid = loadPartTemplate(w, partCache, longShipFile.string(), "cargo_ship_long", tmpPv, tmpVs);

        if (shortTid != 0xFFFF || longTid != 0xFFFF) {
            auto lowStr = [](const std::string& s) { std::string r = s; for (char& c : r) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a'); return r; };
            for (uint32_t i = 0; i < w.props.size(); ++i) {
                auto& pr = w.props[i];
                if (pr.templateId >= w.propTemplates.size()) continue;
                std::string nm = lowStr(w.propTemplates[pr.templateId].name);
                if (shortTid != 0xFFFF && (nm.find("tugboat") != std::string::npos || nm.rfind("tug_", 0) == 0 || nm == "tug")) {
                    pr.templateId = shortTid;
                    pr.y = -2.9f;  // Phase 18.3: lower 0.9m so propellers/rudder sit submerged while orange hull stays afloat
                    logf("port_ships: swapped tugboat[%u] -> cargo_ship_short (48.5m, destructible static)", i);
                } else if (longTid != 0xFFFF && (nm.find("barge") != std::string::npos || nm.find("floating_crane") != std::string::npos)) {
                    // Phase 18.1: Search open deep water clear of BOTH pier/buildings/pads AND other ships (MSG / EVER-STUCK).
                    struct ObsRect { float cx, cz, hx, hz, yaw; bool isShip; };
                    std::vector<ObsRect> obs;
                    obs.reserve(w.buildings.size() + w.pads.size() + 64);
                    for (const auto& b : w.buildings) {
                        float hx = 0.5f * std::fabs(b.x1 - b.x0);
                        float hz = 0.5f * std::fabs(b.z1 - b.z0);
                        obs.push_back({0.5f * (b.x0 + b.x1), 0.5f * (b.z0 + b.z1), hx, hz, 0.0f, false});
                    }
                    for (const auto& pd : w.pads) {
                        float hx = 0.5f * std::fabs(pd.x1 - pd.x0);
                        float hz = 0.5f * std::fabs(pd.z1 - pd.z0);
                        obs.push_back({0.5f * (pd.x0 + pd.x1), 0.5f * (pd.z0 + pd.z1), hx, hz, 0.0f, false});
                    }
                    for (uint32_t j = 0; j < w.props.size(); ++j) {
                        if (j == i) continue;
                        const auto& op = w.props[j];
                        if (op.templateId >= w.propTemplates.size()) continue;
                        const auto& ot = w.propTemplates[op.templateId];
                        std::string onm = lowStr(ot.name);
                        bool isShip = (op.templateId == shortTid || op.templateId == longTid ||
                                       onm.find("ship") != std::string::npos || onm.find("msg") != std::string::npos ||
                                       onm.find("ever") != std::string::npos || onm.find("tug") != std::string::npos ||
                                       onm.find("barge") != std::string::npos);
                        float hx = 0.5f * float(ot.sx) * ot.voxelSize;
                        float hz = 0.5f * float(ot.sz) * ot.voxelSize;
                        bool isBigStruct = (std::max(hx, hz) >= 4.0f) ||
                                           onm.find("building") != std::string::npos ||
                                           onm.find("office") != std::string::npos ||
                                           onm.find("warehouse") != std::string::npos ||
                                           onm.find("pier") != std::string::npos ||
                                           onm.find("quay") != std::string::npos ||
                                           onm.find("dock") != std::string::npos ||
                                           onm.find("crane") != std::string::npos;
                        if (isShip || isBigStruct) {
                            obs.push_back({op.x, op.z, hx, hz, op.yaw, isShip});
                        }
                    }

                    const auto& lt = w.propTemplates[longTid];
                    const float shipHx = 0.5f * float(lt.sx) * lt.voxelSize; // ~6.45m
                    const float shipHz = 0.5f * float(lt.sz) * lt.voxelSize; // ~31.35m
                    const float seaY = w.terrain.seaLevel;
                    const bool hasTerrain = (w.terrain.n > 0 && !w.terrain.heights.empty());

                    auto rectClearance = [](float ax, float az, float ahx, float ahz, float ayaw,
                                            float bx, float bz, float bhx, float bhz, float byaw) -> float {
                        // Conservative separating-axis clearance distance (negative = overlap)
                        float ca = std::cos(ayaw), sa = std::sin(ayaw);
                        float cb = std::cos(byaw), sb = std::sin(byaw);
                        float dx = bx - ax, dz = bz - az;
                        float aex0 = std::fabs(ca) * ahx + std::fabs(sa) * ahz;
                        float aez0 = std::fabs(sa) * ahx + std::fabs(ca) * ahz;
                        float bex0 = std::fabs(cb) * bhx + std::fabs(sb) * bhz;
                        float bez0 = std::fabs(sb) * bhx + std::fabs(cb) * bhz;
                        float gx = std::fabs(dx) - (aex0 + bex0);
                        float gz = std::fabs(dz) - (aez0 + bez0);
                        if (gx >= 0.0f && gz >= 0.0f) return std::sqrt(gx * gx + gz * gz);
                        return std::max(gx, gz);
                    };

                    [[maybe_unused]] auto evalCandidate = [&](float cx, float cz, float yaw, float& outMinClear) -> bool {
                        if (hasTerrain) {
                            float cy = std::cos(yaw), sy = std::sin(yaw);
                            const float sxOff[3] = {-shipHx, 0.0f, shipHx};
                            const float szOff[3] = {-shipHz, 0.0f, shipHz};
                            for (int ix = 0; ix < 3; ++ix) {
                                for (int iz = 0; iz < 3; ++iz) {
                                    float wx = cx + cy * sxOff[ix] + sy * szOff[iz];
                                    float wz = cz - sy * sxOff[ix] + cy * szOff[iz];
                                    if (w.terrain.heightAt(wx, wz) > seaY - 0.8f) {
                                        outMinClear = -100.0f;
                                        return false;
                                    }
                                }
                            }
                        }
                        float minC = 1e9f;
                        for (const auto& o : obs) {
                            float c = rectClearance(cx, cz, shipHx, shipHz, yaw, o.cx, o.cz, o.hx, o.hz, o.yaw);
                            float req = o.isShip ? 10.0f : 8.0f;
                            float margin = c - req;
                            if (margin < minC) minC = margin;
                        }
                        outMinClear = minC;
                        return minC >= 0.0f;
                    };

                    float origX = pr.x, origZ = pr.z, origYaw = pr.yaw;
                    // Phase 18.2: Determine harbor-basin direction (from original crane_barge toward MSG / EVER-STUCK)
                    // so the ship NEVER jumps across the pier to the outer side of the harbor!
                    float harborX = 0.0f, harborZ = 0.0f;
                    float bestShipD2 = 1e18f;
                    for (const auto& o : obs) {
                        if (!o.isShip) continue;
                        float dx = o.cx - origX, dz = o.cz - origZ;
                        float d2 = dx * dx + dz * dz;
                        if (d2 > 25.0f && d2 < bestShipD2) {
                            bestShipD2 = d2;
                            harborX = dx;
                            harborZ = dz;
                        }
                    }
                    bool hasHarborDir = (bestShipD2 < 1e17f);
                    if (hasHarborDir) {
                        float hl = std::sqrt(harborX * harborX + harborZ * harborZ);
                        harborX /= hl;
                        harborZ /= hl;
                    }

                    // Override pier clearance inside harbor basin to 4.0m (keep 10.0m from other ships)
                    auto evalHarbor = [&](float cx, float cz, float yaw, float& outMinClear) -> bool {
                        if (hasTerrain) {
                            float cy = std::cos(yaw), sy = std::sin(yaw);
                            const float sxOff[3] = {-shipHx, 0.0f, shipHx};
                            const float szOff[3] = {-shipHz, 0.0f, shipHz};
                            for (int ix = 0; ix < 3; ++ix) {
                                for (int iz = 0; iz < 3; ++iz) {
                                    float wx = cx + cy * sxOff[ix] + sy * szOff[iz];
                                    float wz = cz - sy * sxOff[ix] + cy * szOff[iz];
                                    if (w.terrain.heightAt(wx, wz) > seaY - 0.8f) {
                                        outMinClear = -100.0f;
                                        return false;
                                    }
                                }
                            }
                        }
                        float minC = 1e9f;
                        for (const auto& o : obs) {
                            float c = rectClearance(cx, cz, shipHx, shipHz, yaw, o.cx, o.cz, o.hx, o.hz, o.yaw);
                            float req = o.isShip ? 10.0f : 4.0f;
                            float margin = c - req;
                            if (margin < minC) minC = margin;
                        }
                        outMinClear = minC;
                        return minC >= 0.0f;
                    };

                    float bestX = origX, bestZ = origZ, bestYaw = origYaw;
                    float bestScore = -1e9f;
                    bool foundValid = false;

                    // Search harbor-basin half-space first (dot >= 0.0), then slightly wider only if needed.
                    const float yawTries[2] = {origYaw, origYaw + 1.5707963f};
                    for (int pass = 0; pass < 2 && !foundValid; ++pass) {
                        for (int yi = 0; yi < 2 && !foundValid; ++yi) {
                            float candYaw = yawTries[yi];
                            for (float r = 0.0f; r <= 120.0f && !foundValid; r += 4.0f) {
                                int steps = (r < 0.5f) ? 1 : 32;
                                for (int k = 0; k < steps; ++k) {
                                    float ang = (6.2831853f * float(k)) / float(steps);
                                    float dx = std::cos(ang) * r;
                                    float dz = std::sin(ang) * r;
                                    if (pass == 0 && hasHarborDir && r > 0.5f) {
                                        // Strictly keep candidate on the harbor-basin side (toward MSG/EVER-STUCK)
                                        float dot = dx * harborX + dz * harborZ;
                                        if (dot < -0.5f) continue;
                                    }
                                    float cx = origX + dx;
                                    float cz = origZ + dz;
                                    float mc = -1e9f;
                                    if (evalHarbor(cx, cz, candYaw, mc)) {
                                        bestX = cx; bestZ = cz; bestYaw = candYaw;
                                        bestScore = mc;
                                        foundValid = true;
                                        break;
                                    }
                                    if (mc > bestScore) {
                                        bestScore = mc;
                                        bestX = cx; bestZ = cz; bestYaw = candYaw;
                                    }
                                }
                            }
                        }
                    }

                    pr.x = bestX;
                    pr.z = bestZ;
                    pr.yaw = bestYaw;
                    pr.templateId = longTid;
                    pr.y = -2.9f;  // Phase 18.3: lower 0.9m so propellers/rudder sit submerged
                    logf("port_ships: swapped crane_barge[%u] -> cargo_ship_long (62.7m, openWater=%d margin=%.1fm, pos=(%.1f,%.1f), offset=%.1fm)",
                         i, foundValid ? 1 : 0, bestScore, bestX, bestZ,
                         std::sqrt((bestX - origX)*(bestX - origX) + (bestZ - origZ)*(bestZ - origZ)));
                }
            }
        }
    }

    for (uint32_t i = 0; i < w.props.size(); ++i) {
        auto& p = w.props[i];
        if (p.templateId >= w.propTemplates.size()) continue;
        const std::string nm = w.propTemplates[p.templateId].name;
        PortEntity e;
        PortEntityKind kind = classifyAsset(nm, e);
        if (kind == PortEntityKind::None) continue;

        e.propIndex = i;
        e.templateId = p.templateId;
        e.kind = kind;
        e.assetId = nm;
        e.basePos = Vec3(p.x, p.y, p.z);
        e.yaw = p.yaw;

        // Try loading articulated rig.json from data/vehicles/<asset_id>/rig.json
        std::filesystem::path rigDir = std::filesystem::path("data") / "vehicles" / nm;
        std::filesystem::path rigPath = rigDir / "rig.json";
        if (std::filesystem::is_regular_file(rigPath, ec)) {
            std::ifstream f(rigPath, std::ios::binary);
            std::string jsonTxt((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            RJVal root;
            RJParser parser{jsonTxt, 0};
            if (parser.val(root) && root.type == RJVal::Obj) {
                // Swap monolithic template for chassis.agvox so the body itself is destructible
                if (const RJVal* jCh = root.get("chassis")) {
                    if (const RJVal* jFile = jCh->get("file")) {
                        Vec3 pv; float vs = 0.03125f;
                        uint16_t chTid = loadPartTemplate(w, partCache, (rigDir / jFile->s).string(), nm, pv, vs);
                        if (chTid != 0xFFFF) {
                            p.templateId = chTid;
                            e.chassisYOffset = -pv.y * vs;
                            p.y = e.basePos.y + e.chassisYOffset;  // align chassis bottom cleanly from rig pivot_y
                            e.templateId = chTid;
                            e.hasRig = true;
                        }
                    }
                }
                if (const RJVal* jH = root.get("hitch")) {
                    if (const RJVal* jFw = jH->get("fifth_wheel_pos")) e.hitchPos = jFw->toVec3(e.hitchPos);
                    if (const RJVal* jKp = jH->get("kingpin_pos")) e.kingpinPos = jKp->toVec3(e.kingpinPos);
                }
                if (const RJVal* jEx = root.get("driver_exit")) {
                    e.exitLocalOffset = jEx->toVec3(e.exitLocalOffset);
                }
                if (const RJVal* jWh = root.get("wheels"); jWh && jWh->type == RJVal::Arr) {
                    for (const RJVal& wj : jWh->arr) {
                        const RJVal* jf = wj.get("file");
                        const RJVal* jp = wj.get("pos");
                        if (!jf || !jp) continue;
                        Vec3 pv; float vs = 0.03125f;
                        uint16_t wt = loadPartTemplate(w, partCache, (rigDir / jf->s).string(), nm + "_" + jf->s, pv, vs);
                        if (wt == 0xFFFF) continue;
                        RigWheel rw;
                        rw.name = wj.get("name") ? wj.get("name")->s : jf->s;
                        rw.templateId = wt;
                        rw.localPos = jp->toVec3();
                        rw.pivotVox = pv;
                        rw.voxelSize = vs;
                        rw.radius = wj.get("radius") ? (float)wj.get("radius")->n : 0.5f;
                        rw.steerable = wj.get("steerable") ? wj.get("steerable")->b : false;
                        rw.driven = wj.get("driven") ? wj.get("driven")->b : false;
                        e.wheels.push_back(std::move(rw));
                    }
                }
                if (const RJVal* jJn = root.get("joints"); jJn && jJn->type == RJVal::Arr) {
                    for (const RJVal& jj : jJn->arr) {
                        const RJVal* jf = jj.get("file");
                        const RJVal* jp = jj.get("pivot");
                        if (!jf || !jp) continue;
                        Vec3 pv; float vs = 0.03125f;
                        uint16_t jt = loadPartTemplate(w, partCache, (rigDir / jf->s).string(), nm + "_" + jf->s, pv, vs);
                        if (jt == 0xFFFF) continue;
                        RigJoint rj;
                        rj.name = jj.get("name") ? jj.get("name")->s : jf->s;
                        rj.isPrismatic = (jj.get("type") && jj.get("type")->s == "prismatic");
                        rj.templateId = jt;
                        rj.pivot = jp->toVec3();
                        rj.axis = jj.get("axis") ? jj.get("axis")->toVec3(Vec3(1, 0, 0)) : Vec3(1, 0, 0);
                        rj.pivotVox = pv;
                        rj.voxelSize = vs;
                        rj.minVal = jj.get("min") ? (float)jj.get("min")->n : 0.0f;
                        rj.maxVal = jj.get("max") ? (float)jj.get("max")->n : 1.0f;
                        rj.value = 0.0f;
                        e.joints.push_back(std::move(rj));
                    }
                }
                if (e.hasRig) ++rigsLoaded;
            }
        }
        entities_.push_back(std::move(e));
    }

    if (!entities_.empty()) {
        logf("port_entities: %zu ground vehicles/trailers (%d articulated rigs loaded)", entities_.size(), rigsLoaded);
    }
}

void PortEntities::init(const world::World& w) {
    if (!entities_.empty()) return;
    prepareRigs(const_cast<world::World&>(w));
}

int PortEntities::findNearestEnterable(const Vec3& feet) const {
    int best = -1;
    float bestD = 1e9f;
    for (int i = 0; i < (int)entities_.size(); ++i) {
        const PortEntity& e = entities_[i];
        if (e.kind == PortEntityKind::Trailer || e.flooded || e.enterRange <= 0.0f) continue;
        float d = std::hypot(e.basePos.x - feet.x, e.basePos.z - feet.z);
        if (d <= e.enterRange && d < bestD) { bestD = d; best = i; }
    }
    return best;
}

int PortEntities::findNearestTrailer(const PortEntity& truck, float maxDist) const {
    if (truck.kind != PortEntityKind::Truck) return -1;
    int best = -1;
    float bestD = 1e9f;
    Quat q = Quat::axisAngle(Vec3(0, 1, 0), truck.yaw);
    Vec3 fwWorld = truck.basePos + q.rotate(truck.hitchPos);
    for (int i = 0; i < (int)entities_.size(); ++i) {
        const PortEntity& tr = entities_[i];
        if (tr.kind != PortEntityKind::Trailer) continue;
        Quat tq = Quat::axisAngle(Vec3(0, 1, 0), tr.yaw);
        Vec3 kpWorld = tr.basePos + tq.rotate(tr.kingpinPos);
        float d = std::hypot(kpWorld.x - fwWorld.x, kpWorld.z - fwWorld.z);
        if (d <= maxDist && d < bestD) { bestD = d; best = i; }
    }
    return best;
}

std::string PortEntities::formatPrompt(const PortEntity& e, bool occupied, float dist, bool canAttach,
                                       ScriptHost* scripts, std::string& outTitle) const {
    const char* mod = isLiftKind(e.kind) ? "PortCrane" : "PortTruck";
    outTitle = fallbackTitle(e.kind);
    if (scripts && scripts->ok()) {
        ScriptHost::Table tbl = {
            {"asset_id", ScriptHost::Val::str(e.assetId)},
            {"dist", ScriptHost::Val::num(dist)},
            {"range", ScriptHost::Val::num(e.enterRange)},
            {"occupied", ScriptHost::Val::boolean(occupied)},
            {"attached", ScriptHost::Val::boolean(e.attached)},
            {"holding", ScriptHost::Val::boolean(e.attached)},
            {"can_attach", ScriptHost::Val::boolean(canAttach)},
        };
        std::string lbl = scripts->callStr(mod, "label", tbl);
        if (!lbl.empty()) outTitle = lbl;
        std::string pr = scripts->callStr(mod, "prompt", tbl);
        if (!pr.empty()) return pr;
    }
    if (occupied) {
        if (isLiftKind(e.kind))
            return e.attached ? "WASD Drive | LMB/RMB Lift/Lower | Space Release | F Exit"
                              : "WASD Drive | LMB/RMB Lift/Lower | Space Grab | F Exit";
        if (e.attached) return "WASD Drive | Space Detach Trailer | F Exit";
        if (canAttach) return "WASD Drive | Space Hitch Trailer | F Exit";
        return "WASD Drive | F Exit";
    }
    return std::string("Drive ") + outTitle;
}

PortPrompt PortEntities::updatePrompt(const Vec3& playerFeet, ScriptHost* scripts) const {
    PortPrompt pr;
    if (entities_.empty()) return pr;
    if (activeIdx_ >= 0 && activeIdx_ < (int)entities_.size()) {
        const PortEntity& e = entities_[activeIdx_];
        pr.visible = true; pr.occupied = true; pr.keyBadge = "F";
        pr.action = formatPrompt(e, true, 0.0f, findNearestTrailer(e, 8.5f) >= 0, scripts, pr.title);
        // Phase 13: Live clean telemetry appended directly to single driving bar (no duplicate stacked hints)
        char tele[96];
        const int kmh = (int)std::round(std::fabs(e.speed) * 3.6f);
        if (e.attached && e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size() && !isLiftKind(e.kind)) {
            const float relDeg = wrapAngle(entities_[e.attachedIdx].yaw - e.yaw) * 57.29578f;
            std::snprintf(tele, sizeof(tele), "  |  %d km/h  |  Trailer %+.0f deg", kmh, relDeg);
        } else if (isLiftKind(e.kind) && !e.joints.empty()) {
            const RigJoint& j = e.joints[0];
            if (j.isPrismatic)
                std::snprintf(tele, sizeof(tele), "  |  %d km/h  |  Lift %.1fm", kmh, j.value);
            else
                std::snprintf(tele, sizeof(tele), "  |  %d km/h  |  Boom %.0f deg", kmh, j.value * 57.29578f);
        } else {
            std::snprintf(tele, sizeof(tele), "  |  %d km/h", kmh);
        }
        pr.action += tele;
        return pr;
    }
    int idx = findNearestEnterable(playerFeet);
    if (idx >= 0) {
        const PortEntity& e = entities_[idx];
        float d = std::hypot(e.basePos.x - playerFeet.x, e.basePos.z - playerFeet.z);
        pr.visible = true; pr.occupied = false; pr.keyBadge = "F"; pr.dist = d;
        pr.action = formatPrompt(e, false, d, false, scripts, pr.title);
    }
    return pr;
}

bool PortEntities::toggleEnterExit(const Vec3& playerFeet, ScriptHost* scripts, Vec3& outExitFeet, std::string& outMsg) {
    if (activeIdx_ >= 0 && activeIdx_ < (int)entities_.size()) {
        PortEntity& e = entities_[activeIdx_];
        e.speed = 0.0f;
        Quat q = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
        outExitFeet = e.basePos + q.rotate(e.exitLocalOffset);
        if (outExitFeet.y < seaLevel_ + 0.5f) outExitFeet.y = seaLevel_ + 0.5f;
        std::string title = fallbackTitle(e.kind);
        activeIdx_ = -1;
        outMsg = "Exited " + title;
        return true;
    }
    int idx = findNearestEnterable(playerFeet);
    if (idx < 0) return false;
    activeIdx_ = idx;
    const PortEntity& e = entities_[activeIdx_];
    std::string title;
    outMsg = formatPrompt(e, true, 0.0f, findNearestTrailer(e, 8.5f) >= 0, scripts, title);
    Quat q = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
    outExitFeet = e.basePos + q.rotate(e.exitLocalOffset);
    return true;
}

Vec3 PortEntities::computeCarryPoint(const PortEntity& e) const {
    Quat rot = vehicleRotation(e);
    if (e.kind == PortEntityKind::ReachStacker) {
        float boomAngle = 0.0f;
        Vec3 boomPivot(0.0f, 3.5f, -3.0f);
        bool hasSpreader = false;
        Vec3 spreaderPivot(0.0f, 7.5f, 4.5f);
        float spreaderBottomDrop = 2.0f;
        for (const RigJoint& j : e.joints) {
            if (j.name == "boom") { boomAngle = j.value; boomPivot = j.pivot; }
            if (j.name == "spreader") {
                hasSpreader = true;
                spreaderPivot = j.pivot;
                spreaderBottomDrop = std::max(0.4f, j.pivotVox.y * j.voxelSize);
            }
        }
        if (hasSpreader) {
            Vec3 rel = spreaderPivot - boomPivot;
            Vec3 tipLocal = boomPivot + Quat::axisAngle(Vec3(1, 0, 0), -boomAngle).rotate(rel);
            return e.basePos + rot.rotate(tipLocal + Vec3(0.0f, -spreaderBottomDrop, 0.0f));
        }
    }
    Vec3 fwd = forwardFromYaw(e.yaw);
    return e.basePos + fwd * (e.halfLength + 1.8f) + Vec3(0.0f, 0.25f + e.liftHeight, 0.0f);
}

namespace {

static std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

static bool hasSubstr(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

// Recognizes EVERY liftable cargo item (containers, ISO tanks, tank containers, crates, pallets, pipes, drums, etc.)
// while strictly excluding static buildings, cranes, ships, trains, trucks, trailers, silos, and oversized structures.
static bool isLiftableCargo(const world::PropTemplate& t) {
    const float h = (float)t.sy * t.voxelSize;
    const float l = (float)t.sx * t.voxelSize;
    const float w = (float)t.sz * t.voxelSize;
    if (h < 0.25f || h > 4.8f || std::max(l, w) > 16.5f) return false;

    const std::string n = toLowerAscii(t.name);
    if (n.empty()) return false;

    // Strict exclusions: vehicles, cranes, ships, trains, static architecture, fixed storage silos/tanks
    static const char* kExclude[] = {
        "crane", "gantry", "sts_", "rtg_", "ship", "boat", "tug", "barge", "vessel",
        "train", "locomotive", "railcar", "railway", "rail_", "wagon",
        "reach_stacker", "reachstacker", "building", "shed",
        "warehouse", "silo", "office", "tower", "lamp", "light", "pole", "bollard",
        "fence", "wall", "gate", "tree", "bush", "dock", "pier", "quay", "road",
        "sign", "barrier", "cone", "hydrant", "fuel_station", "grain_", "storage_tank",
        "silo_tank", "fuel_tank"
    };
    for (const char* ex : kExclude) {
        if (hasSubstr(n, ex)) return false;
    }

    // Positive cargo patterns
    static const char* kInclude[] = {
        "container", "tank", "crate", "pallet", "cargo", "pipe", "drum", "barrel",
        "box", "coil", "cable", "reel", "timber", "lumber", "beam", "bundle",
        "bag", "sack", "reefer", "flat_rack", "open_top", "machinery", "generator",
        "car", "van", "pickup", "forklift", "trailer", "chassis_", "truck", "semi_", "tractor"
    };
    for (const char* inc : kInclude) {
        if (hasSubstr(n, inc)) return true;
    }
    return false;
}

static void propHalfExtents(const world::PropInstance& p, const world::PropTemplate& t,
                            float& outHx, float& outHz, float& outH) {
    const float lx = (float)t.sx * 0.5f * t.voxelSize;
    const float lz = (float)t.sz * 0.5f * t.voxelSize;
    const float c = std::fabs(std::cos(p.yaw));
    const float s = std::fabs(std::sin(p.yaw));
    outHx = lx * c + lz * s;
    outHz = lx * s + lz * c;
    outH = (float)t.sy * t.voxelSize;
}

static bool isOnTrailerDeck(const PortEntity& tr, const world::PropInstance& p,
                            float padX, float padZ, float minLocalY, float maxLocalY, Vec3& outLocal) {
    const Quat invTr = Quat::axisAngle(Vec3(0, 1, 0), -tr.yaw);
    outLocal = invTr.rotate(Vec3(p.x - tr.basePos.x, p.y - tr.basePos.y, p.z - tr.basePos.z));
    if (std::fabs(outLocal.x) > tr.halfWidth + padX) return false;
    if (std::fabs(outLocal.z) > tr.halfLength + padZ) return false;
    if (outLocal.y < minLocalY || outLocal.y > maxLocalY) return false;
    return true;
}

static bool hasCargoAbove(uint32_t pi, const world::World& w, int ignoreProp) {
    if (pi >= w.props.size()) return false;
    const auto& p = w.props[pi];
    if (p.templateId >= w.propTemplates.size()) return false;
    float pHx = 0, pHz = 0, pH = 0;
    propHalfExtents(p, w.propTemplates[p.templateId], pHx, pHz, pH);
    const float pTop = p.y + pH;

    for (uint32_t qi = 0; qi < (uint32_t)w.props.size(); ++qi) {
        if (qi == pi || (int)qi == ignoreProp) continue;
        const auto& q = w.props[qi];
        if (q.templateId >= w.propTemplates.size()) continue;
        const auto& qt = w.propTemplates[q.templateId];
        if (!isLiftableCargo(qt)) continue;
        if (q.y < pTop - 0.55f || q.y > pTop + 0.90f) continue;
        float qHx = 0, qHz = 0, qH = 0;
        propHalfExtents(q, qt, qHx, qHz, qH);
        const float margin = 0.35f;
        if (std::fabs(q.x - p.x) < (pHx + qHx - margin) &&
            std::fabs(q.z - p.z) < (pHz + qHz - margin)) {
            return true;
        }
    }
    return false;
}

static void captureTrailerCargo(PortEntity& tr, const std::vector<PortEntity>& entities, const world::World& w) {
    const Quat invTr = Quat::axisAngle(Vec3(0, 1, 0), -tr.yaw);
    for (uint32_t pi = 0; pi < (uint32_t)w.props.size(); ++pi) {
        if (pi == tr.propIndex) continue;
        // Skip if already attached to this trailer or held by a lift vehicle
        bool skip = false;
        for (const auto& ac : tr.cargo) {
            if (ac.propIndex == (int)pi) { skip = true; break; }
        }
        if (skip) continue;
        for (const PortEntity& other : entities) {
            if (other.propIndex == pi) { skip = true; break; }
            if (other.heldContainerProp == (int)pi) { skip = true; break; }
        }
        if (skip) continue;

        const auto& p = w.props[pi];
        if (p.templateId >= w.propTemplates.size()) continue;
        if (!isLiftableCargo(w.propTemplates[p.templateId])) continue;

        Vec3 local;
        if (!isOnTrailerDeck(tr, p, 0.9f, 0.9f, 0.15f, 6.2f, local)) continue;

        PortEntity::AttachedCargo ac;
        ac.propIndex = (int)pi;
        ac.localOffset = invTr.rotate(Vec3(p.x - tr.basePos.x, p.y - tr.basePos.y, p.z - tr.basePos.z));
        ac.relYaw = wrapAngle(p.yaw - tr.yaw);
        tr.cargo.push_back(ac);
    }
}


struct OBB2D {
    float cx, cz;
    float ux, uz; // local right unit axis
    float vx, vz; // local forward unit axis
    float hw, hl; // half-width (along u), half-length (along v)
};

static OBB2D makeOBB2D(float cx, float cz, float yaw, float halfW, float halfL) {
    const float c = std::cos(yaw), s = std::sin(yaw);
    return OBB2D{ cx, cz, c, -s, s, c, halfW, halfL };
}

// Exact 2D Separating Axis Theorem between two rotated boxes.
// Returns true on overlap and outputs minimum translation vector (mtvX, mtvZ) to push A out of B.
static bool obbOverlap2D(const OBB2D& a, const OBB2D& b, float& outMtvX, float& outMtvZ) {
    const float axes[4][2] = {
        { a.ux, a.uz }, { a.vx, a.vz },
        { b.ux, b.uz }, { b.vx, b.vz }
    };
    const float dx = a.cx - b.cx;
    const float dz = a.cz - b.cz;
    float minOverlap = 1e9f;
    float bestAx = 0.0f, bestAz = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const float ax = axes[i][0], az = axes[i][1];
        const float dist = dx * ax + dz * az;
        const float ra = a.hw * std::fabs(a.ux * ax + a.uz * az) +
                         a.hl * std::fabs(a.vx * ax + a.vz * az);
        const float rb = b.hw * std::fabs(b.ux * ax + b.uz * az) +
                         b.hl * std::fabs(b.vx * ax + b.vz * az);
        const float overlap = (ra + rb) - std::fabs(dist);
        if (overlap <= 0.0f) return false;
        if (overlap < minOverlap) {
            minOverlap = overlap;
            const float sgn = (dist >= 0.0f) ? 1.0f : -1.0f;
            bestAx = ax * sgn;
            bestAz = az * sgn;
        }
    }
    outMtvX = bestAx * minOverlap;
    outMtvZ = bestAz * minOverlap;
    return true;
}

} // namespace

void PortEntities::step(float dt, float throttle, float steer, bool spacePressed, bool lmbDown, bool rmbDown,
                        world::World& w, Props& props, Physics& physics, const TerrainSystem& terrain, ScriptHost* /*scripts*/,
                        std::string& outNotice, bool& outForceExit, Vec3& outForceExitPos, CrashFn onCrash, PropHitFn onPropHit) {
    outNotice.clear();
    outForceExit = false;
    // Always simulate gravity & water sinking for ANY airborne or flooded unoccupied vehicle (so it settles on the seabed, never freezes mid-water)
    auto stepPassivePhysics = [&](PortEntity& pe, float stepDt) {
        if (pe.kind == PortEntityKind::Trailer) return;
        if (!pe.flooded && (std::fabs(pe.vx) > 0.02f || std::fabs(pe.vz) > 0.02f || std::fabs(pe.rollVel) > 0.01f || std::fabs(pe.pitchVel) > 0.01f)) {
            const float pox = pe.basePos.x, poz = pe.basePos.z;
            pe.basePos.x += pe.vx * stepDt;
            pe.basePos.z += pe.vz * stepDt;
            const float damp = std::max(0.0f, 1.0f - 5.5f * stepDt);
            pe.vx *= damp;
            pe.vz *= damp;
            pe.speed = 0.0f;
            const float kP = 28.0f, cP = 6.2f;
            pe.pitchVel += (-kP * pe.pitch - cP * pe.pitchVel) * stepDt;
            pe.rollVel  += (-kP * pe.roll  - cP * pe.rollVel) * stepDt;
            pe.pitch = std::clamp(pe.pitch + pe.pitchVel * stepDt, -0.35f, 0.35f);
            pe.roll  = std::clamp(pe.roll  + pe.rollVel  * stepDt, -0.35f, 0.35f);
            syncEntityTransform(pe, pox, poz, w, props, physics);
        }
        const float oldX = pe.basePos.x, oldZ = pe.basePos.z;
        std::vector<JPH::BodyID> ig;
        if (auto b = props.colliderBody(pe.propIndex); !b.IsInvalid()) ig.push_back(b);
        if (pe.heldContainerProp >= 0) if (auto b = props.colliderBody((uint32_t)pe.heldContainerProp); !b.IsInvalid()) ig.push_back(b);
        if (pe.attachedIdx >= 0 && pe.attachedIdx < (int)entities_.size())
            if (auto b = props.colliderBody(entities_[pe.attachedIdx].propIndex); !b.IsInvalid()) ig.push_back(b);
        const float terrY = terrain.height(pe.basePos.x, pe.basePos.z);
        float startY = pe.basePos.y + 1.5f;
        float gY = terrY;
        Physics::RayHit rh = physics.castRayIgnore(Vec3(pe.basePos.x, startY, pe.basePos.z), Vec3(0, -1, 0), 26.0f, ig);
        if (rh.hit && rh.point.y <= pe.basePos.y + 0.75f) gY = std::max(terrY, rh.point.y);
        const float targetY = gY;
        if (pe.basePos.y > targetY + 0.06f) {
            pe.airborne = true;
            const bool inWater = (pe.basePos.y < seaLevel_);
            const float gAccel = inWater ? (kGravity * 0.42f) : kGravity;
            pe.vy -= gAccel * stepDt;
            if (inWater) pe.vy *= std::max(0.0f, 1.0f - 2.6f * stepDt);
            pe.basePos.y += pe.vy * stepDt;
            if (pe.basePos.y < targetY) {
                pe.basePos.y = targetY;
                pe.vy = 0.0f;
                pe.airborne = false;
            }
            if (inWater) {
                pe.speed *= std::max(0.0f, 1.0f - 3.5f * stepDt);
                pe.pitch *= std::max(0.0f, 1.0f - 1.5f * stepDt);
                pe.roll *= std::max(0.0f, 1.0f - 1.5f * stepDt);
            }
            syncEntityTransform(pe, oldX, oldZ, w, props, physics);
        } else {
            pe.basePos.y = targetY;
            pe.vy = 0.0f;
            pe.airborne = false;
            pe.pitch *= std::max(0.0f, 1.0f - 4.0f * stepDt);
            pe.roll *= std::max(0.0f, 1.0f - 4.0f * stepDt);
        }
    };

    for (int i = 0; i < (int)entities_.size(); ++i) {
        if (i == activeIdx_) continue;
        PortEntity& pe = entities_[i];
        if (pe.airborne || (pe.flooded && pe.basePos.y > seaLevel_ - 6.9f)) {
            stepPassivePhysics(pe, dt);
        }
    }

    auto isHeldOrFalling = [&](int pi) -> bool {
        for (const PortEntity& pe : entities_) if (pe.heldContainerProp == pi) return true;
        for (const FallingProp& fp : fallingProps_) if (fp.propIndex == pi) return true;
        return false;
    };

    auto triggerUnsupportedFall = [&](int seedIgnore) {
        // Multi-pass bottom-up support check (Teardown rule: every liftable cargo falls unless supported underneath!)
        std::vector<int> cargoIdx;
        cargoIdx.reserve(w.props.size());
        for (uint32_t pi = 0; pi < (uint32_t)w.props.size(); ++pi) {
            if ((int)pi == seedIgnore || props.isRemoved(pi)) continue;
            const auto& p = w.props[pi];
            if (p.templateId >= w.propTemplates.size()) continue;
            if (!isLiftableCargo(w.propTemplates[p.templateId])) continue;
            cargoIdx.push_back((int)pi);
        }
        std::sort(cargoIdx.begin(), cargoIdx.end(), [&](int a, int b) {
            return w.props[a].y < w.props[b].y;
        });
        for (int pass = 0; pass < 4; ++pass) {
            bool anyDropped = false;
            for (int pi : cargoIdx) {
                if (isHeldOrFalling(pi)) continue;
                bool lockedOnTrailer = false;
                for (const PortEntity& pe : entities_) {
                    for (const auto& ac : pe.cargo) if (ac.propIndex == pi) { lockedOnTrailer = true; break; }
                    if (lockedOnTrailer) break;
                }
                if (lockedOnTrailer) continue;

                const auto& p = w.props[pi];
                float pHx = 0, pHz = 0, pH = 0;
                propHalfExtents(p, w.propTemplates[p.templateId], pHx, pHz, pH);
                float supportY = terrain.height(p.x, p.z);

                // Trailer deck support (rotated footprint)
                for (const PortEntity& tr : entities_) {
                    if (tr.kind != PortEntityKind::Trailer) continue;
                    Vec3 loc;
                    if (isOnTrailerDeck(tr, p, 0.7f, 0.7f, 0.1f, 2.2f, loc)) {
                        supportY = std::max(supportY, tr.basePos.y + 1.32f);
                    }
                }
                // Ground/pier raycast ignoring self
                std::vector<JPH::BodyID> ig;
                if (auto b = props.colliderBody((uint32_t)pi); !b.IsInvalid()) ig.push_back(b);
                Physics::RayHit rh = physics.castRayIgnore(Vec3(p.x, p.y + 0.35f, p.z), Vec3(0, -1, 0), 2.5f, ig);
                if (rh.hit && rh.point.y <= p.y + 0.25f) {
                    supportY = std::max(supportY, rh.point.y);
                }
                // Support from another grounded (non-falling, non-held) cargo prop directly underneath
                for (int qi : cargoIdx) {
                    if (qi == pi || isHeldOrFalling(qi)) continue;
                    const auto& q = w.props[qi];
                    float qHx = 0, qHz = 0, qH = 0;
                    propHalfExtents(q, w.propTemplates[q.templateId], qHx, qHz, qH);
                    const float qTop = q.y + qH;
                    if (qTop > p.y + 0.4f || qTop < p.y - 0.6f) continue;
                    if (std::fabs(q.x - p.x) < (pHx + qHx - 0.35f) &&
                        std::fabs(q.z - p.z) < (pHz + qHz - 0.35f)) {
                        supportY = std::max(supportY, qTop);
                    }
                }
                if (p.y > supportY + 0.38f) {
                    fallingProps_.push_back({pi, 0.0f});
                    anyDropped = true;
                }
            }
            if (!anyDropped) break;
        }
    };

    // Simulate real gravity on ALL dropped/unsupported cargo (never float in midair!)
    for (size_t fi = 0; fi < fallingProps_.size(); ) {
        FallingProp& fp = fallingProps_[fi];
        if (fp.propIndex < 0 || fp.propIndex >= (int)w.props.size()) { fallingProps_.erase(fallingProps_.begin() + fi); continue; }
        world::PropInstance& cp = w.props[fp.propIndex];
        float ox = cp.x, oz = cp.z;
        std::vector<JPH::BodyID> ig;
        if (auto b = props.colliderBody((uint32_t)fp.propIndex); !b.IsInvalid()) ig.push_back(b);
        float floorY = terrain.height(cp.x, cp.z);

        // Check landing on ANY trailer deck (rotated footprint) — supports MULTIPLE small items & tanks!
        int landedTrailer = -1;
        for (int ei = 0; ei < (int)entities_.size(); ++ei) {
            const PortEntity& tr = entities_[ei];
            if (tr.kind != PortEntityKind::Trailer) continue;
            Vec3 loc;
            if (isOnTrailerDeck(tr, cp, 0.75f, 0.75f, 0.10f, 6.5f, loc)) {
                float deckY = tr.basePos.y + 1.32f;
                if (cp.y >= deckY - 0.35f && deckY > floorY) { floorY = deckY; landedTrailer = ei; }
            }
        }
        // Check landing on another cargo prop (if that prop is on a trailer, auto-attach to that trailer too!)
        if (cp.templateId < w.propTemplates.size()) {
            float cHx = 0, cHz = 0, cH = 0;
            propHalfExtents(cp, w.propTemplates[cp.templateId], cHx, cHz, cH);
            for (uint32_t qi = 0; qi < (uint32_t)w.props.size(); ++qi) {
                if ((int)qi == fp.propIndex || props.isRemoved(qi) || isHeldOrFalling((int)qi)) continue;
                const auto& q = w.props[qi];
                if (q.templateId >= w.propTemplates.size()) continue;
                const auto& qt = w.propTemplates[q.templateId];
                if (!isLiftableCargo(qt)) continue;
                float qHx = 0, qHz = 0, qH = 0;
                propHalfExtents(q, qt, qHx, qHz, qH);
                const float qTop = q.y + qH;
                if (qTop > cp.y + 0.30f) continue;
                if (std::fabs(q.x - cp.x) < (cHx + qHx - 0.30f) &&
                    std::fabs(q.z - cp.z) < (cHz + qHz - 0.30f)) {
                    if (qTop > floorY) {
                        floorY = qTop;
                        landedTrailer = -1;
                        for (int ei = 0; ei < (int)entities_.size(); ++ei) {
                            for (const auto& ac : entities_[ei].cargo) {
                                if (ac.propIndex == (int)qi) { landedTrailer = ei; break; }
                            }
                            if (landedTrailer >= 0) break;
                        }
                    }
                }
            }
        }
        Physics::RayHit rh = physics.castRayIgnore(Vec3(cp.x, cp.y + 0.4f, cp.z), Vec3(0, -1, 0), 30.0f, ig);
        if (rh.hit && rh.point.y <= cp.y + 0.25f && rh.point.y > floorY) { floorY = rh.point.y; landedTrailer = -1; }

        fp.vy -= kGravity * dt;
        cp.y += fp.vy * dt;
        if (cp.y <= floorY) {
            cp.y = floorY;
            props.moveInstance((uint32_t)fp.propIndex, ox, oz, cp.x, cp.y, cp.z, cp.yaw, physics);
            if (landedTrailer >= 0) {
                PortEntity& tr = entities_[landedTrailer];
                // Remove from any other trailer first
                for (PortEntity& other : entities_) {
                    other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                        [&](const PortEntity::AttachedCargo& c) { return c.propIndex == fp.propIndex; }), other.cargo.end());
                }
                const Quat invTr = Quat::axisAngle(Vec3(0, 1, 0), -tr.yaw);
                PortEntity::AttachedCargo ac;
                ac.propIndex = fp.propIndex;
                ac.localOffset = invTr.rotate(Vec3(cp.x - tr.basePos.x, cp.y - tr.basePos.y, cp.z - tr.basePos.z));
                ac.relYaw = wrapAngle(cp.yaw - tr.yaw);
                tr.cargo.push_back(ac);
            }
            if (fp.vy < -2.2f && onCrash) onCrash(Vec3(cp.x, cp.y + 0.2f, cp.z), Vec3(0, -1, 0), Vec3(1, 0, 0), 0.5f, -fp.vy, false);
            fallingProps_.erase(fallingProps_.begin() + fi);
            continue;
        }
        props.moveInstance((uint32_t)fp.propIndex, ox, oz, cp.x, cp.y, cp.z, cp.yaw, physics);
        ++fi;
    }

    if (activeIdx_ < 0 || activeIdx_ >= (int)entities_.size()) return;
    PortEntity& e = entities_[activeIdx_];

    // 1. Fifth-wheel hitching & container grab/release (Space)
    if (spacePressed) {
        if (e.kind == PortEntityKind::Truck) {
            if (e.attached && e.attachedIdx >= 0) {
                e.attached = false; e.attachedIdx = -1;
                outNotice = "Trailer detached.";
            } else {
                int trIdx = findNearestTrailer(e, 8.5f);
                if (trIdx >= 0) {
                    e.attached = true; e.attachedIdx = trIdx;
                    PortEntity& tr = entities_[trIdx];
                    tr.cargo.clear();
                    captureTrailerCargo(tr, entities_, w);
                    outNotice = tr.cargo.empty() ? "Trailer hitched!" : ("Trailer hitched with " + std::to_string(tr.cargo.size()) + " cargo item(s)!");
                } else {
                    outNotice = "Back closer to a trailer to hitch.";
                }
            }
        } else if (isLiftKind(e.kind)) {
            if (e.attached && e.heldContainerProp >= 0) {
                int cidx = e.heldContainerProp;
                e.attached = false; e.heldContainerProp = -1;
                if (cidx < (int)w.props.size()) {
                    fallingProps_.push_back({cidx, 0.0f});  // real gravity drop on release!
                }
                outNotice = "Container released!";
            } else {
                Vec3 probe = computeCarryPoint(e);
                int bestC = -1; float bestD = 9.5f; float bestY = -1e9f;
                bool blockedByStack = false;
                bool tooHeavy = false;
                for (size_t pi = 0; pi < w.props.size(); ++pi) {
                    if ((uint32_t)pi == e.propIndex || props.isRemoved((uint32_t)pi)) continue;
                    const auto& p = w.props[pi];
                    if (p.templateId >= w.propTemplates.size()) continue;
                    const auto& qt = w.propTemplates[p.templateId];
                    if (!isLiftableCargo(qt)) continue;
                    float d = std::hypot(p.x - probe.x, p.z - probe.z);
                    if (d > 9.5f) continue;
                    const float volM3 = ((float)qt.sx * qt.voxelSize) *
                                        ((float)qt.sy * qt.voxelSize) *
                                        ((float)qt.sz * qt.voxelSize);
                    if (volM3 > e.maxLiftVolM3) {
                        tooHeavy = true;
                        continue;
                    }
                    if (hasCargoAbove((uint32_t)pi, w, e.heldContainerProp)) {
                        blockedByStack = true;
                        continue;
                    }
                    // Pick top-most cargo first if nearly aligned, else nearest
                    if (p.y > bestY + 0.8f || (std::fabs(p.y - bestY) <= 0.8f && d < bestD)) {
                        bestD = d; bestY = p.y; bestC = (int)pi;
                    }
                }
                if (bestC >= 0) {
                    for (PortEntity& other : entities_) {
                        other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                            [&](const PortEntity::AttachedCargo& c) { return c.propIndex == bestC; }), other.cargo.end());
                    }
                    e.attached = true; e.heldContainerProp = bestC;
                    // Teardown counterweight physics: heavier load tips forklift nose down realistically!
                    const auto& lt = w.propTemplates[w.props[bestC].templateId];
                    const float lVol = ((float)lt.sx * lt.voxelSize) * ((float)lt.sy * lt.voxelSize) * ((float)lt.sz * lt.voxelSize);
                    const float loadRatio = std::clamp(lVol / std::max(1.0f, e.maxLiftVolM3), 0.1f, 1.0f);
                    e.pitchVel += 0.35f * loadRatio;
                    // If grabbing a parked tractor, detach any trailer first cleanly
                    for (PortEntity& other : entities_) {
                        if ((int)other.propIndex == bestC) { other.attached = false; other.attachedIdx = -1; }
                        if (other.attachedIdx >= 0 && (int)entities_[other.attachedIdx].propIndex == bestC) {
                            other.attached = false; other.attachedIdx = -1;
                        }
                    }
                    // Immediately drop anything left unsupported!
                    triggerUnsupportedFall(bestC);
                    outNotice = "Cargo locked!";
                } else if (blockedByStack) {
                    outNotice = "Remove upper cargo first!";
                } else if (tooHeavy) {
                    outNotice = "Cargo too heavy for this vehicle! Use Reach Stacker.";
                } else {
                    outNotice = "Move closer to cargo to grab.";
                }
            }
        }
    }

    // 2. Real articulated boom / spreader / forks motion (LMB = raise, RMB = lower)
    if (isLiftKind(e.kind)) {
        const float liftDir = (lmbDown ? 1.0f : 0.0f) - (rmbDown ? 1.0f : 0.0f);
        if (lmbDown && !e.attached && e.kind == PortEntityKind::Forklift) {
            // Auto-engage weight-appropriate vehicle/cargo directly on the yellow forks when raising (Teardown feel!)
            Vec3 probe = computeCarryPoint(e);
            int bestC = -1; float bestD = 5.5f;
            for (size_t pi = 0; pi < w.props.size(); ++pi) {
                if ((uint32_t)pi == e.propIndex || props.isRemoved((uint32_t)pi)) continue;
                const auto& p = w.props[pi];
                if (p.templateId >= w.propTemplates.size()) continue;
                const auto& qt = w.propTemplates[p.templateId];
                if (!isLiftableCargo(qt)) continue;
                float d = std::hypot(p.x - probe.x, p.z - probe.z);
                if (d > bestD) continue;
                const float volM3 = ((float)qt.sx * qt.voxelSize) * ((float)qt.sy * qt.voxelSize) * ((float)qt.sz * qt.voxelSize);
                if (volM3 > e.maxLiftVolM3 || hasCargoAbove((uint32_t)pi, w, -1)) continue;
                bestD = d; bestC = (int)pi;
            }
            if (bestC >= 0) {
                e.attached = true; e.heldContainerProp = bestC;
                const auto& lt = w.propTemplates[w.props[bestC].templateId];
                const float lVol = ((float)lt.sx * lt.voxelSize) * ((float)lt.sy * lt.voxelSize) * ((float)lt.sz * lt.voxelSize);
                e.pitchVel += 0.35f * std::clamp(lVol / std::max(1.0f, e.maxLiftVolM3), 0.1f, 1.0f);
                for (PortEntity& other : entities_) {
                    if ((int)other.propIndex == bestC) { other.attached = false; other.attachedIdx = -1; }
                    if (other.attachedIdx >= 0 && (int)entities_[other.attachedIdx].propIndex == bestC) {
                        other.attached = false; other.attachedIdx = -1;
                    }
                    other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                        [&](const PortEntity::AttachedCargo& c) { return c.propIndex == bestC; }), other.cargo.end());
                }
                triggerUnsupportedFall(bestC);
                outNotice = "Forks locked & lifting!";
            }
        }
        if (std::fabs(liftDir) > 0.01f) {
            for (RigJoint& j : e.joints) {
                if (j.isPrismatic) {
                    j.value = std::clamp(j.value + liftDir * 1.8f * dt, j.minVal, j.maxVal);
                    e.liftHeight = j.value;
                } else if (j.name == "boom") {
                    j.value = std::clamp(j.value + liftDir * 0.65f * dt, j.minVal, j.maxVal);
                    e.liftHeight = std::max(0.0f, (j.value - j.minVal) * 6.0f);
                }
            }
            if (e.joints.empty()) {
                e.liftHeight = std::clamp(e.liftHeight + liftDir * 3.5f * dt, 0.0f, 8.0f);
            }
        }
    }

    // 3. Teardown-style tire grip, friction circle, torque curve, load mass, and suspension transfer
    const float oldX = e.basePos.x, oldZ = e.basePos.z;
    const float oldYaw = e.yaw;
    const Vec3 oldFwWorld = e.basePos + Quat::axisAngle(Vec3(0, 1, 0), e.yaw).rotate(e.hitchPos);
    if (e.crashCooldown > 0.0f) e.crashCooldown = std::max(0.0f, e.crashCooldown - dt);

    // Effective vehicle mass factor (hauling a hitched trailer + cargo feels planted and heavy)
    float massFactor = 1.0f;
    if (e.kind == PortEntityKind::Truck && e.attached && e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size()) {
        massFactor = 1.55f + 0.18f * (float)entities_[e.attachedIdx].cargo.size();
    } else if (isLiftKind(e.kind) && e.attached && e.heldContainerProp >= 0) {
        massFactor = 1.25f;
    }

    // Smooth visual wheel steering angle (+-30 deg), slightly slower on heavy rigs
    const float steerResp = (e.kind == PortEntityKind::Truck) ? 7.2f : 9.0f;
    const float targetSteer = steer * 0.52f;
    e.steerAngle += (targetSteer - e.steerAngle) * std::min(1.0f, dt * steerResp);

    Vec3 fwd = forwardFromYaw(e.yaw);
    Vec3 right(fwd.z, 0.0f, -fwd.x);
    float vFwd = e.vx * fwd.x + e.vz * fwd.z;
    float vLat = e.vx * right.x + e.vz * right.z;

    if (!e.flooded && !e.airborne) {
        // Steering scales with real speed using bicycle-like ramp & heavy-vehicle high-speed understeer
        if (std::fabs(vFwd) > 0.08f && std::fabs(e.steerAngle) > 0.004f) {
            const float dirSign = (vFwd >= 0.0f) ? 1.0f : -1.0f;
            const float speedRamp = std::clamp(std::fabs(vFwd) / 3.2f, 0.12f, 1.0f);
            const float hiSpeedUndersteer = 1.0f / (1.0f + std::max(0.0f, std::fabs(vFwd) - 7.5f) * 0.075f);
            const float hitchTurnDamp = (massFactor > 1.2f) ? 0.86f : 1.0f;
            e.yaw = wrapAngle(e.yaw + (e.steerAngle / 0.52f) * e.turnRate * speedRamp * hiSpeedUndersteer * hitchTurnDamp * dirSign * dt);
            fwd = forwardFromYaw(e.yaw);
            right = Vec3(fwd.z, 0.0f, -fwd.x);
            vFwd = e.vx * fwd.x + e.vz * fwd.z;
            vLat = e.vx * right.x + e.vz * right.z;
        }

        // Real torque curve (strong low-gear pull, tapering toward max speed) + rolling & aero drag
        const bool braking = (throttle * vFwd < -0.15f);
        const float speedFrac = std::clamp(std::fabs(vFwd) / std::max(1.0f, e.maxSpeed), 0.0f, 1.0f);
        const float torqueCurve = 1.22f - 0.52f * speedFrac;  // strong low-end diesel torque!
        const float effectiveAccel = (braking ? (e.accel * 2.10f) : (e.accel * torqueCurve)) / massFactor;
        const float maxGripAccel = (e.kind == PortEntityKind::Truck) ? 13.5f : 15.5f;

        float aLong = 0.0f;
        if (std::fabs(throttle) > 0.01f) {
            aLong = throttle * effectiveAccel;
            vFwd += aLong * dt;
        } else {
            // Natural engine braking + tire rolling resistance + quadratic aero drag
            const float dragDecel = 3.2f + 0.018f * vFwd * vFwd;
            const float dv = dragDecel * dt;
            if (std::fabs(vFwd) <= dv) vFwd = 0.0f;
            else vFwd -= (vFwd > 0.0f ? dv : -dv);
            aLong = -dragDecel * (vFwd >= 0.0f ? 1.0f : -1.0f);
        }
        vFwd = std::clamp(vFwd, -e.maxSpeed * 0.42f, e.maxSpeed);

        // Teardown-authentic cornering drift + friction circle + static/kinetic lateral tire grip!
        const float yawRateEst = (e.steerAngle / 0.52f) * e.turnRate * std::clamp(std::fabs(vFwd) / 3.2f, 0.12f, 1.0f);
        const float centrifugalLat = vFwd * yawRateEst;  // real lateral cornering acceleration (m/s^2)
        const float longUse = std::clamp(std::fabs(aLong) / maxGripAccel, 0.0f, 0.88f);
        const float latBudget = std::sqrt(std::max(0.22f, 1.0f - longUse * longUse));
        // High-speed hard cornering triggers smooth, controllable Teardown rear power-slide!
        const bool hardCornerDrift = (std::fabs(vFwd) > 5.0f && std::fabs(steer) > 0.45f);
        const float absLat = std::fabs(vLat);
        const float staticGrip = (e.kind == PortEntityKind::Truck) ? 11.0f : 13.5f;
        const float driftGrip  = (e.kind == PortEntityKind::Truck) ?  4.4f :  6.2f;
        float baseLatGrip = staticGrip;
        if (hardCornerDrift) {
            const float slipBlend = std::clamp((std::fabs(centrifugalLat) - 3.5f) / 7.0f, 0.0f, 1.0f);
            baseLatGrip = staticGrip * (1.0f - slipBlend) + driftGrip * slipBlend;
        }
        const float kineticScale = (absLat > 2.2f) ? std::clamp(1.0f - (absLat - 2.2f) * 0.07f, 0.58f, 1.0f) : 1.0f;
        const float latGrip = baseLatGrip * latBudget * kineticScale;
        vLat *= std::max(0.0f, 1.0f - latGrip * dt);
        if (std::fabs(vLat) < 0.02f && std::fabs(steer) < 0.02f) vLat = 0.0f;

        e.vx = fwd.x * vFwd + right.x * vLat;
        e.vz = fwd.z * vFwd + right.z * vLat;
        e.speed = vFwd;

        // Realistic critically-damped heavy vehicle suspension (subtle, physical weight transfer — never exaggerated!)
        const float massRollBoost = (e.kind == PortEntityKind::Truck) ? 1.15f : 0.80f;
        const float tgtPitch = std::clamp(-aLong * 0.0042f, -0.05f, 0.05f);
        const float tgtRoll  = std::clamp(-centrifugalLat * 0.0068f * massRollBoost, -0.085f, 0.085f);
        const float kSpring = (e.kind == PortEntityKind::Truck) ? 14.0f : 18.0f;
        const float cDamper = (e.kind == PortEntityKind::Truck) ?  6.2f :  7.2f;
        e.pitchVel += (kSpring * (tgtPitch - e.pitch) - cDamper * e.pitchVel) * dt;
        e.rollVel  += (kSpring * (tgtRoll  - e.roll)  - cDamper * e.rollVel)  * dt;
        e.pitch = std::clamp(e.pitch + e.pitchVel * dt, -0.45f, 0.45f);
        e.roll  = std::clamp(e.roll  + e.rollVel  * dt, -0.45f, 0.45f);
    } else if (e.flooded) {
        e.vx *= std::max(0.0f, 1.0f - 4.0f * dt);
        e.vz *= std::max(0.0f, 1.0f - 4.0f * dt);
        e.speed = e.vx * fwd.x + e.vz * fwd.z;
    }

    // 4. Bulletproof collision + INVISIBLE VEHICLE-ONLY SHORELINE GUARDRAIL + Teardown crash destruction
    float nextX = e.basePos.x + e.vx * dt;
    float nextZ = e.basePos.z + e.vz * dt;
    const float impactSpeed = std::hypot(e.vx, e.vz);
    bool blocked = false;
    Vec3 crashHitPos = e.basePos + fwd * e.halfLength + Vec3(0.0f, 0.35f, 0.0f);
    Vec3 crashNormal(-fwd.x, 0.0f, -fwd.z);
    Vec3 crashDir = (impactSpeed > 0.05f) ? Vec3(e.vx / impactSpeed, 0.0f, e.vz / impactSpeed) : fwd;

    auto isSelfOrAttached = [&](uint32_t hp) -> bool {
        if (hp == e.propIndex) return true;
        if (e.heldContainerProp >= 0 && (int)hp == e.heldContainerProp) return true;
        if (e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size()) {
            const PortEntity& tr = entities_[e.attachedIdx];
            if (hp == tr.propIndex) return true;
            for (const auto& ac : tr.cargo) if (ac.propIndex >= 0 && (uint32_t)ac.propIndex == hp) return true;
        }
        return false;
    };

    std::vector<JPH::BodyID> selfIgnore;
    if (auto b = props.colliderBody(e.propIndex); !b.IsInvalid()) selfIgnore.push_back(b);
    if (e.heldContainerProp >= 0) if (auto b = props.colliderBody((uint32_t)e.heldContainerProp); !b.IsInvalid()) selfIgnore.push_back(b);
    if (e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size()) {
        const PortEntity& tr = entities_[e.attachedIdx];
        if (auto b = props.colliderBody(tr.propIndex); !b.IsInvalid()) selfIgnore.push_back(b);
        for (const auto& ac : tr.cargo)
            if (ac.propIndex >= 0) if (auto b = props.colliderBody((uint32_t)ac.propIndex); !b.IsInvalid()) selfIgnore.push_back(b);
    }

    auto samplePointFloor = [&](float wx, float wz) -> float {
        const float ty = terrain.height(wx, wz);
        Physics::RayHit rh = physics.castRayIgnore(Vec3(wx, e.basePos.y + 1.5f, wz), Vec3(0, -1, 0), 10.0f, selfIgnore);
        if (rh.hit && rh.point.y <= e.basePos.y + 0.75f) return std::max(ty, rh.point.y);
        return ty;
    };

    // 4a. Invisible Vehicle-Only Shoreline Guardrail (keeps EVERY bumper corner on dry land/pier; player on foot unaffected!)
    if (!e.flooded && e.basePos.y >= seaLevel_ - 0.1f) {
        auto allCornersOnLand = [&](float cx, float cz) -> bool {
            const float padL = e.halfLength * 0.92f;
            const float padW = e.halfWidth * 0.92f;
            const Vec3 c0(cx + fwd.x * padL + right.x * padW, 0, cz + fwd.z * padL + right.z * padW);
            const Vec3 c1(cx + fwd.x * padL - right.x * padW, 0, cz + fwd.z * padL - right.z * padW);
            const Vec3 c2(cx - fwd.x * padL + right.x * padW, 0, cz - fwd.z * padL + right.z * padW);
            const Vec3 c3(cx - fwd.x * padL - right.x * padW, 0, cz - fwd.z * padL - right.z * padW);
            const float minLandY = seaLevel_ + 0.05f;
            return samplePointFloor(c0.x, c0.z) >= minLandY &&
                   samplePointFloor(c1.x, c1.z) >= minLandY &&
                   samplePointFloor(c2.x, c2.z) >= minLandY &&
                   samplePointFloor(c3.x, c3.z) >= minLandY;
        };
        if (!allCornersOnLand(nextX, nextZ) && allCornersOnLand(oldX, oldZ)) {
            if (allCornersOnLand(nextX, oldZ)) { nextZ = oldZ; e.vz = 0.0f; }
            else if (allCornersOnLand(oldX, nextZ)) { nextX = oldX; e.vx = 0.0f; }
            else { nextX = oldX; nextZ = oldZ; e.vx = 0.0f; e.vz = 0.0f; e.speed = 0.0f; }
        }
    }

    bool hitWorldVoxel = false;
    bool hitSolidProp = false;
    bool hadAabbPush = false;
    int hitPropIdx = -1;
    if (impactSpeed > 0.02f) {
        // 4b. Dual-height 3-ray Jolt bumper sweep with native BodyFilter (walls, buildings, portal crane legs)
        Vec3 moveDir = crashDir;
        float maxCheck = e.halfLength + impactSpeed * dt + ((e.kind == PortEntityKind::Forklift && !e.attached) ? 0.72f : (isLiftKind(e.kind) ? 0.15f : 0.06f));
        const float latOffsets[3] = { -e.halfWidth * 0.72f, 0.0f, e.halfWidth * 0.72f };
        const float heights[2] = { 0.85f, 2.0f };
        for (float hy : heights) {
            for (float lat : latOffsets) {
                Vec3 origin = e.basePos + Vec3(0.0f, hy, 0.0f) + right * lat;
                Physics::RayHit rh = physics.castRayIgnore(origin, moveDir, maxCheck, selfIgnore);
                if (!rh.hit) continue;
                const BodyTag hitTag = tagOf(rh.userData);
                if (hitTag == BodyTag::VoxelBody) {
                    // Dynamic damaged vehicle/container/rubble: shove it in Jolt & keep moving (NEVER a solid brick wall!)
                    if (!rh.body.IsInvalid()) {
                        const float pushMag = std::max(3.5f, impactSpeed * 1.15f);
                        physics.bi().AddLinearVelocity(rh.body, toJ(Vec3(crashDir.x * pushMag, 1.2f, crashDir.z * pushMag)));
                    }
                    continue;
                }
                blocked = true;
                crashHitPos = Vec3(rh.point.x, e.basePos.y + 0.55f, rh.point.z);
                Vec3 n(rh.normal.x, 0.0f, rh.normal.z);
                float nLen = std::hypot(n.x, n.z);
                crashNormal = (nLen > 0.05f) ? Vec3(n.x / nLen, 0.0f, n.z / nLen) : Vec3(-crashDir.x, 0.0f, -crashDir.z);
                if (hitTag == BodyTag::StaticProp) {
                    hitSolidProp = true;
                    hitPropIdx = (int)idOf(rh.userData);
                    hitWorldVoxel = false;
                } else {
                    hitWorldVoxel = true;
                }
                break;
            }
            if (blocked) break;
        }

        // 4c. Exact rotated 2D SAT OBB overlap (zero +41% diagonal invisible wall!) against ALL non-portal props
        const OBB2D vBox = makeOBB2D(nextX, nextZ, e.yaw, e.halfWidth * 0.94f, e.halfLength * 0.94f);
        const float vMinY = e.basePos.y + 0.35f;
        const float vMaxY = e.basePos.y + 3.2f;

        for (uint32_t pi = 0; pi < (uint32_t)w.props.size(); ++pi) {
            if (isSelfOrAttached(pi) || props.isRemoved(pi)) continue;
            const auto& p = w.props[pi];
            if (p.templateId >= w.propTemplates.size()) continue;
            const auto& t = w.propTemplates[p.templateId];
            const float pH = (float)t.sy * t.voxelSize;
            if (pH < 0.35f) continue;
            if (t.name.rfind("sts_gantry_crane", 0) == 0 || t.name.rfind("rtg_crane", 0) == 0) continue;
            if (p.y + pH < vMinY || p.y > vMaxY) continue;

            const OBB2D pBox = makeOBB2D(p.x, p.z, p.yaw, (float)t.sx * 0.48f * t.voxelSize, (float)t.sz * 0.48f * t.voxelSize);
            float mtvX = 0.0f, mtvZ = 0.0f;
            if (obbOverlap2D(vBox, pBox, mtvX, mtvZ)) {
                blocked = true;
                hitSolidProp = true;
                hadAabbPush = true;
                hitPropIdx = (int)pi;
                const float ml = std::hypot(mtvX, mtvZ);
                if (ml > 1e-4f) {
                    crashNormal = Vec3(mtvX / ml, 0.0f, mtvZ / ml);
                    nextX += mtvX * 1.01f;
                    nextZ += mtvZ * 1.01f;
                } else {
                    crashNormal = Vec3(-fwd.x, 0.0f, -fwd.z);
                }
                crashHitPos = Vec3((nextX + p.x) * 0.5f, e.basePos.y + 0.85f, (nextZ + p.z) * 0.5f);
            }
        }
    }

    if (blocked) {
        // Real Teardown dynamic prop conversion & VEHICLE-TO-VEHICLE momentum ramming!
        const float minPropImpact = isLiftKind(e.kind) ? 1.1f : 2.0f;
        if (hitSolidProp && hitPropIdx >= 0 && hitPropIdx < (int)w.props.size() && !props.isRemoved((uint32_t)hitPropIdx) &&
            impactSpeed >= minPropImpact && onPropHit) {
            int hitEntityIdx = -1;
            for (int ei = 0; ei < (int)entities_.size(); ++ei) {
                if ((int)entities_[ei].propIndex == hitPropIdx) { hitEntityIdx = ei; break; }
            }
            if (hitEntityIdx >= 0 && hitEntityIdx != activeIdx_) {
                PortEntity& other = entities_[hitEntityIdx];
                const float massRatio = isLiftKind(e.kind) ? 0.65f : 0.85f;
                const float shove = std::max(2.8f, impactSpeed * massRatio);
                other.vx += crashDir.x * shove;
                other.vz += crashDir.z * shove;
                other.pitchVel += (crashDir.z * 0.55f) * std::min(2.5f, impactSpeed * 0.28f);
                other.rollVel  += (-crashDir.x * 0.65f) * std::min(2.5f, impactSpeed * 0.30f);
                // 90% weaker vehicle durability (10x impact damage!) — parked trucks & trailers crumble on hit!
                other.hp = std::max(0.0f, other.hp - impactSpeed * 18.0f);
                e.hp = std::max(0.0f, e.hp - impactSpeed * 12.0f);
                // Convert unoccupied rammed vehicle/trailer into a real destructible voxel body with instant directional hole!
                if (impactSpeed >= 1.4f && onPropHit) {
                    float keep = onPropHit((uint32_t)hitPropIdx, crashHitPos, crashDir, impactSpeed * 1.45f);
                    if (keep >= 0.0f) {
                        other.hp = 0.0f;
                        e.vx *= keep;
                        e.vz *= keep;
                        e.speed = e.vx * fwd.x + e.vz * fwd.z;
                        e.pitchVel += (e.speed >= 0.0f ? 0.75f : -0.75f);
                        hitSolidProp = false;
                        blocked = false;
                    }
                }
                if (blocked) {
                    e.vx *= 0.32f; e.vz *= 0.32f;
                    e.speed = e.vx * fwd.x + e.vz * fwd.z;
                    e.pitchVel -= 0.65f;
                    hadAabbPush = false;
                }
            }
            const auto& hp = w.props[hitPropIdx];
            if (hitEntityIdx < 0 && hp.templateId < w.propTemplates.size() && isLiftableCargo(w.propTemplates[hp.templateId])) {
                for (PortEntity& other : entities_) {
                    other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                        [&](const PortEntity::AttachedCargo& c) { return c.propIndex == hitPropIdx; }), other.cargo.end());
                }
                float propKeep = onPropHit((uint32_t)hitPropIdx, crashHitPos, crashDir, impactSpeed);
                if (propKeep >= 0.0f) {
                    triggerUnsupportedFall(hitPropIdx);
                    e.hp = std::max(0.0f, e.hp - impactSpeed * 12.0f);  // 90% weaker Teardown fragility
                    e.pitchVel += (e.speed >= 0.0f ? 0.55f : -0.55f);
                    e.vx *= propKeep;
                    e.vz *= propKeep;
                    e.speed = e.vx * fwd.x + e.vz * fwd.z;
                    e.basePos.x = oldX + e.vx * dt;
                    e.basePos.z = oldZ + e.vz * dt;
                    hitSolidProp = false;
                    blocked = false;
                }
            }
        }
    }

    if (blocked) {
        float keepFrac = -1.0f;
        if (impactSpeed >= (isLiftKind(e.kind) ? 1.4f : 2.0f) && e.crashCooldown <= 0.0f && onCrash) {
            e.hp = std::max(0.0f, e.hp - impactSpeed * 20.0f);  // 90% weaker Teardown fragility
            e.crashCooldown = 0.10f;
            e.pitchVel += (e.speed >= 0.0f ? 0.72f : -0.72f);
            keepFrac = onCrash(crashHitPos, crashDir, right, e.halfWidth, impactSpeed, hitWorldVoxel && !hitSolidProp);
        }

        // CRITICAL ANTI-GHOSTING CHECK (fixes pole/wall piercing in image_fd71c7.webp!):
        // ONLY advance if the path in front of the cab is ACTUALLY CLEAR after carving!
        bool pathClearAfterCarve = false;
        if (hitWorldVoxel && !hitSolidProp && keepFrac > 0.05f) {
            Vec3 verifyOrigin = e.basePos + Vec3(0.0f, 1.35f, 0.0f);
            Physics::RayHit recheck = physics.castRayIgnore(verifyOrigin, crashDir, e.halfLength + 0.30f, selfIgnore);
            pathClearAfterCarve = !recheck.hit;
        }

        if (pathClearAfterCarve) {
            e.vx *= keepFrac;
            e.vz *= keepFrac;
            e.speed = e.vx * fwd.x + e.vz * fwd.z;
            e.basePos.x += e.vx * dt;
            e.basePos.z += e.vz * dt;
        } else {
            // Deflect & slide cleanly on the OUTSIDE surface (NEVER move inside a pole/wall!)
            e.basePos.x = (hitSolidProp && hadAabbPush) ? nextX : oldX;
            e.basePos.z = (hitSolidProp && hadAabbPush) ? nextZ : oldZ;
            const float vn = e.vx * crashNormal.x + e.vz * crashNormal.z;
            if (vn < 0.0f) {
                const float bounce = (impactSpeed > 6.0f) ? 0.24f : 0.12f;
                e.vx -= (1.0f + bounce) * vn * crashNormal.x;
                e.vz -= (1.0f + bounce) * vn * crashNormal.z;
                const float tx = -crashNormal.z, tz = crashNormal.x;
                const float vt = e.vx * tx + e.vz * tz;
                e.vx -= vt * 0.12f * tx;
                e.vz -= vt * 0.12f * tz;
            }
            e.speed = e.vx * fwd.x + e.vz * fwd.z;
        }
    } else {
        e.basePos.x = nextX;
        e.basePos.z = nextZ;
    }

    // 5. Real gravity, native BodyFilter ground raycasts (ZERO self-hits inside chassis.agvox!) + Terrain floor
    auto sampleGround = [&](const Vec3& wp, bool& hit) -> float {
        const float terrY = terrain.height(wp.x, wp.z);
        float startY = e.basePos.y + (e.basePos.y < seaLevel_ ? 0.6f : 1.5f);
        Physics::RayHit rh = physics.castRayIgnore(Vec3(wp.x, startY, wp.z), Vec3(0, -1, 0), 26.0f, selfIgnore);
        if (rh.hit && rh.point.y <= e.basePos.y + 0.75f) {
            hit = true;
            return std::max(terrY, rh.point.y);
        }
        hit = (terrY >= seaLevel_ - 0.1f);
        return terrY;
    };

    // Phase 11: Independent per-wheel Jolt raycast suspension (curbs, ramps, rubble, craters) + Anti-Roll Bar!
    const Quat chassisRot = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
    int groundedWheels = 0;
    float sumWheelGround = 0.0f;
    float sumPitchNum = 0.0f, sumPitchDen = 0.0f;
    float sumRollNum = 0.0f, sumRollDen = 0.0f;
    float arbRollTorque = 0.0f;

    if (e.hasRig && !e.wheels.empty()) {
        const float restHeight = 0.5f;
        for (RigWheel& rw : e.wheels) {
            rw.prevCompression = rw.compression;
            const float travel = std::clamp(rw.suspTravel, 0.16f, 0.36f);
            // World mount sits above wheel hub at rest
            Vec3 mountWorld = e.basePos + chassisRot.rotate(Vec3(rw.localPos.x, rw.localPos.y + travel, rw.localPos.z));
            const float rayLen = travel * 2.0f + rw.radius + 0.45f;
            const float terrY = terrain.height(mountWorld.x, mountWorld.z);
            float groundY = terrY;
            bool hit = (terrY >= seaLevel_ - 0.1f);
            Physics::RayHit rh = physics.castRayIgnore(mountWorld, Vec3(0, -1, 0), rayLen, selfIgnore);
            if (rh.hit && rh.point.y <= mountWorld.y - 0.05f) {
                groundY = std::max(terrY, rh.point.y);
                hit = true;
            }
            const float wheelBottomAtRest = e.basePos.y + rw.localPos.y - rw.radius;
            const float heightDiff = groundY - wheelBottomAtRest;  // >0 = bump/curb pushing wheel UP
            if (hit && heightDiff >= -travel * 1.15f) {
                rw.grounded = true;
                rw.compression = std::clamp(restHeight + heightDiff / std::max(0.08f, travel), 0.0f, 1.0f);
                const float rawOff = (rw.compression - restHeight) * travel;
                rw.suspOffset += (std::clamp(rawOff, -0.07f, 0.08f) - rw.suspOffset) * std::min(1.0f, dt * 10.0f);
                ++groundedWheels;
                sumWheelGround += groundY - (rw.localPos.y - rw.radius);
                sumPitchNum += (-rw.localPos.z) * heightDiff;
                sumPitchDen += rw.localPos.z * rw.localPos.z + 0.1f;
                sumRollNum  += (rw.localPos.x) * heightDiff;
                sumRollDen  += rw.localPos.x * rw.localPos.x + 0.1f;
            } else {
                rw.grounded = false;
                rw.compression = 0.0f;
                // Droop wheel down cleanly into air/over drop-off
                const float droopOff = -travel * 0.45f;
                rw.suspOffset += (droopOff - rw.suspOffset) * std::min(1.0f, dt * 14.0f);
            }
        }
        // Anti-Roll Bar (ARB): couples left & right wheel pairs on matching axles to resist excessive roll!
        const float kArb = 0.22f;
        for (size_t a = 0; a < e.wheels.size(); ++a) {
            if (e.wheels[a].localPos.x >= 0.0f) continue;
            for (size_t b = 0; b < e.wheels.size(); ++b) {
                if (e.wheels[b].localPos.x <= 0.0f) continue;
                if (std::fabs(e.wheels[a].localPos.z - e.wheels[b].localPos.z) < 0.65f) {
                    const float compDiff = e.wheels[a].compression - e.wheels[b].compression;
                    arbRollTorque += compDiff * kArb;
                    break;
                }
            }
        }
        // Inject dynamic suspension roll damping from real wheel compression difference
        e.rollVel += (-arbRollTorque * 4.5f) * dt;
    }

    bool hC = false, hF = false, hB = false, hL = false, hR = false;
    float gC = sampleGround(e.basePos, hC);
    float gF = sampleGround(e.basePos + fwd * (e.halfLength * 0.65f), hF);
    float gB = sampleGround(e.basePos - fwd * (e.halfLength * 0.65f), hB);
    float gL = sampleGround(e.basePos - right * (e.halfWidth * 0.8f), hL);
    float gR = sampleGround(e.basePos + right * (e.halfWidth * 0.8f), hR);

    // Combine independent wheel raycast average with chassis center ground safety floor
    const float wheelAvgGround = (groundedWheels > 0) ? (sumWheelGround / (float)groundedWheels) : gC;
    const float targetGround = std::max(gC, wheelAvgGround - 0.12f);
    // Real traction ratio: if wheels leave the ground over a jump/edge, torque & grip drop naturally!
    if (e.hasRig && !e.wheels.empty()) {
        const float tractionRatio = (float)groundedWheels / (float)e.wheels.size();
        if (tractionRatio < 0.45f) {
            e.vx *= std::max(0.0f, 1.0f - 0.4f * dt);
            e.vz *= std::max(0.0f, 1.0f - 0.4f * dt);
        }
    }
    const bool inWater = (e.basePos.y < seaLevel_);
    if (inWater) {
        // Real Teardown water drag slows vehicles smoothly proportional to depth
        const float depth = std::clamp((seaLevel_ - e.basePos.y) / 1.5f, 0.0f, 1.0f);
        e.speed *= std::max(0.0f, 1.0f - (2.0f + 4.0f * depth) * dt);
    }

    if (e.basePos.y > targetGround + 0.08f) {
        e.airborne = true;
        const float gAccel = inWater ? (kGravity * 0.42f) : kGravity;
        e.vy -= gAccel * dt;
        if (inWater) e.vy *= std::max(0.0f, 1.0f - 2.6f * dt);
        e.basePos.y += e.vy * dt;
        if (e.basePos.y < targetGround) {
            e.basePos.y = targetGround;
            if (e.vy < -5.0f) e.hp = std::max(0.0f, e.hp - (-e.vy * 4.0f));
            e.vy = 0.0f;
            e.airborne = false;
        }
        // Realistic pitch tipping over quay edge
        if (!hF && hB) e.pitch += (0.50f - e.pitch) * std::min(1.0f, dt * 4.5f);
        else if (hF && !hB) e.pitch += (-0.50f - e.pitch) * std::min(1.0f, dt * 4.5f);
    } else {
        e.basePos.y = targetGround;
        if (e.vy < -5.0f) e.hp = std::max(0.0f, e.hp - (-e.vy * 4.0f));
        e.vy = 0.0f;
        e.airborne = false;
        // Fixed sign convention: wheel heightDiff>0 at +Z (front) pitches nose UP (-pitch in Y-up RH).
        // Drive chassis pitch/roll smoothly from ground plane (clamped tightly to prevent cartoon flipping).
        float slopePitch = (sumPitchDen > 0.2f && groundedWheels >= 2)
            ? std::clamp(std::atan(-sumPitchNum / sumPitchDen), -0.25f, 0.25f)
            : ((hF && hB) ? std::clamp(std::atan2(gB - gF, e.halfLength * 1.3f), -0.25f, 0.25f) : 0.0f);
        float slopeRoll = (sumRollDen > 0.2f && groundedWheels >= 2)
            ? std::clamp(std::atan(sumRollNum / sumRollDen), -0.22f, 0.22f)
            : ((hL && hR) ? std::clamp(std::atan2(gL - gR, e.halfWidth * 1.6f), -0.22f, 0.22f) : 0.0f);
        if (std::fabs(slopePitch) > 0.015f) e.pitch += (std::clamp(slopePitch, -0.45f, 0.45f) - e.pitch) * std::min(1.0f, dt * 4.5f);
        if (std::fabs(slopeRoll) > 0.015f)  e.roll  += (std::clamp(slopeRoll,  -0.45f, 0.45f) - e.roll)  * std::min(1.0f, dt * 4.5f);
    }

    // Flood & kick player out once submerged (vehicle continues sinking cleanly via stepPassivePhysics!)
    if (!e.flooded && e.basePos.y < seaLevel_ - 0.8f) {
        e.flooded = true;
        e.speed *= 0.2f;
        e.hp = std::max(0.0f, e.hp - 35.0f);
        outNotice = "Vehicle flooded and stalled in the sea!";
        outForceExit = true;
        Quat q = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
        outForceExitPos = e.basePos + q.rotate(e.exitLocalOffset);
        outForceExitPos.y = std::max(outForceExitPos.y, seaLevel_ + 1.0f);
        activeIdx_ = -1;
    }

    // 6. Spin wheels strictly by traveled distance / radius
    float ds = e.speed * dt;
    for (RigWheel& rw : e.wheels) {
        if (rw.radius > 0.05f) rw.spin += ds / rw.radius;
    }

    syncEntityTransform(e, oldX, oldZ, w, props, physics);

    // 7. No-slip rear-axle articulated trailer physics + SOLID 2D SAT OBB & Jolt collision (ZERO ghosting!)
    if (e.attached && e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size()) {
        PortEntity& tr = entities_[e.attachedIdx];
        const float trOldX = tr.basePos.x, trOldZ = tr.basePos.z;
        const float trOldYaw = tr.yaw;
        const float kpDist = std::fabs(tr.kingpinPos.z);
        const float trWheelbase = kpDist + tr.halfLength * 0.70f; // kingpin -> rear axle center

        Quat q = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
        Vec3 fwWorld = e.basePos + q.rotate(e.hitchPos);
        Vec3 dHitch(fwWorld.x - oldFwWorld.x, 0.0f, fwWorld.z - oldFwWorld.z);

        // No-slip rear-axle bicycle constraint: trailer rear tires roll along trFwd and do NOT slide sideways like soap!
        Vec3 prevTrFwd = forwardFromYaw(trOldYaw);
        Vec3 prevTrRight(prevTrFwd.z, 0.0f, -prevTrFwd.x);
        const float dsTr = dHitch.x * prevTrFwd.x + dHitch.z * prevTrFwd.z;
        const float dLatHitch = dHitch.x * prevTrRight.x + dHitch.z * prevTrRight.z;
        const float dYawTr = std::atan2(dLatHitch, std::max(2.5f, trWheelbase));
        constexpr float kMaxHitchAngle = 1.22f; // ~70 deg max fifth-wheel articulation (prevents jackknife into cab)
        float relYaw = wrapAngle((trOldYaw + dYawTr) - e.yaw);
        relYaw = std::clamp(relYaw, -kMaxHitchAngle, kMaxHitchAngle);
        float candTrYaw = wrapAngle(e.yaw + relYaw);
        Vec3 candTrFwd = forwardFromYaw(candTrYaw);
        float candTrX = fwWorld.x - candTrFwd.x * kpDist;
        float candTrZ = fwWorld.z - candTrFwd.z * kpDist;

        // Solid collision check for the ENTIRE trailer body (rotated 2D SAT OBB against props + multi-ray Jolt against walls/buildings!)
        auto trailerCollidesAt = [&](float tx, float tz, float tyaw, Vec3& outNormal, Vec3& outHitPos, bool& outHitWorld, int& outHitProp) -> bool {
            outHitWorld = false;
            outHitProp = -1;
            const OBB2D trBox = makeOBB2D(tx, tz, tyaw, tr.halfWidth * 0.94f, tr.halfLength * 0.94f);
            const float trMinY = tr.basePos.y + 0.45f;
            const float trMaxY = tr.basePos.y + 3.6f;

            // (a) Exact 2D SAT OBB vs all non-portal props (containers, tanks, sheds, other trucks!)
            for (uint32_t pi = 0; pi < (uint32_t)w.props.size(); ++pi) {
                if (isSelfOrAttached(pi) || props.isRemoved(pi)) continue;
                const auto& p = w.props[pi];
                if (p.templateId >= w.propTemplates.size()) continue;
                const auto& t = w.propTemplates[p.templateId];
                const float pH = (float)t.sy * t.voxelSize;
                if (pH < 0.35f) continue;
                if (t.name.rfind("sts_gantry_crane", 0) == 0 || t.name.rfind("rtg_crane", 0) == 0) continue;
                if (p.y + pH < trMinY || p.y > trMaxY) continue;
                const OBB2D pBox = makeOBB2D(p.x, p.z, p.yaw, (float)t.sx * 0.5f * t.voxelSize, (float)t.sz * 0.5f * t.voxelSize);
                float mtvX = 0.0f, mtvZ = 0.0f;
                if (obbOverlap2D(trBox, pBox, mtvX, mtvZ)) {
                    const float ml = std::hypot(mtvX, mtvZ);
                    outNormal = (ml > 1e-4f) ? Vec3(mtvX / ml, 0.0f, mtvZ / ml) : Vec3(0, 0, 1);
                    outHitPos = Vec3((tx + p.x) * 0.5f, tr.basePos.y + 1.0f, (tz + p.z) * 0.5f);
                    outHitProp = (int)pi;
                    return true;
                }
            }

            // (b) Multi-ray Jolt sweep along trailer flanks & rear bumper (walls, buildings, crane legs)
            const Vec3 trF = forwardFromYaw(tyaw);
            const Vec3 trR(trF.z, 0.0f, -trF.x);
            const float sampleLng[3] = { -tr.halfLength * 0.85f, 0.0f, tr.halfLength * 0.55f };
            const float rayLen = tr.halfWidth + 0.12f;
            for (float lng : sampleLng) {
                Vec3 mid(tx + trF.x * lng, tr.basePos.y + 1.25f, tz + trF.z * lng);
                for (float sgn : { -1.0f, 1.0f }) {
                    Vec3 dir = trR * sgn;
                    Physics::RayHit rh = physics.castRayIgnore(mid, dir, rayLen, selfIgnore);
                    if (rh.hit && tagOf(rh.userData) != BodyTag::VoxelBody) {
                        outNormal = Vec3(-dir.x, 0.0f, -dir.z);
                        outHitPos = rh.point;
                        const bool isProp = (tagOf(rh.userData) == BodyTag::StaticProp);
                        outHitWorld = !isProp;
                        if (isProp) outHitProp = (int)idOf(rh.userData);
                        return true;
                    }
                }
            }
            // Rear bumper backward ray check (when reversing!)
            if (dsTr < -0.005f) {
                for (float lat : { -tr.halfWidth * 0.7f, 0.0f, tr.halfWidth * 0.7f }) {
                    Vec3 rearOrg(tx + trR.x * lat, tr.basePos.y + 1.25f, tz + trR.z * lat);
                    Physics::RayHit rh = physics.castRayIgnore(rearOrg, trF * -1.0f, tr.halfLength + 0.25f, selfIgnore);
                    if (rh.hit && tagOf(rh.userData) != BodyTag::VoxelBody) {
                        outNormal = trF;
                        outHitPos = rh.point;
                        const bool isProp = (tagOf(rh.userData) == BodyTag::StaticProp);
                        outHitWorld = !isProp;
                        if (isProp) outHitProp = (int)idOf(rh.userData);
                        return true;
                    }
                }
            }
            return false;
        };

        Vec3 trHitNormal(0, 0, 1), trHitPos(candTrX, tr.basePos.y + 1.0f, candTrZ);
        bool trHitWorld = false;
        int trHitProp = -1;
        bool trBlocked = trailerCollidesAt(candTrX, candTrZ, candTrYaw, trHitNormal, trHitPos, trHitWorld, trHitProp);

        if (trBlocked) {
            // Only revert if the old pose itself was clear (so a trailer already nudged near a stack can still pull cleanly AWAY!)
            Vec3 dummyN, dummyP; bool dummyW; int dummyPr;
            const bool oldWasClear = !trailerCollidesAt(trOldX, trOldZ, trOldYaw, dummyN, dummyP, dummyW, dummyPr);
            if (oldWasClear) {
                // Block trailer from slicing into the obstacle AND push back the tractor cleanly!
                tr.basePos.x = trOldX;
                tr.basePos.z = trOldZ;
                tr.yaw = trOldYaw;
                e.basePos.x = oldX;
                e.basePos.z = oldZ;
                e.yaw = oldYaw;
                const float vn = e.vx * trHitNormal.x + e.vz * trHitNormal.z;
                if (vn < 0.0f) {
                    e.vx -= 1.15f * vn * trHitNormal.x;
                    e.vz -= 1.15f * vn * trHitNormal.z;
                } else {
                    e.vx *= 0.25f;
                    e.vz *= 0.25f;
                }
                e.speed = e.vx * fwd.x + e.vz * fwd.z;
                syncEntityTransform(e, oldX, oldZ, w, props, physics);
                if (trHitProp >= 0 && trHitProp < (int)w.props.size() && !props.isRemoved((uint32_t)trHitProp) &&
                    impactSpeed >= 2.4f && onPropHit) {
                    const auto& thp = w.props[trHitProp];
                    if (thp.templateId < w.propTemplates.size() && isLiftableCargo(w.propTemplates[thp.templateId])) {
                        for (PortEntity& other : entities_) {
                            other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                                [&](const PortEntity::AttachedCargo& c) { return c.propIndex == trHitProp; }), other.cargo.end());
                        }
                        if (onPropHit((uint32_t)trHitProp, trHitPos, crashDir, impactSpeed * 0.85f) >= 0.0f) {
                            triggerUnsupportedFall(trHitProp);
                        }
                    }
                }
                if (impactSpeed >= 2.8f && e.crashCooldown <= 0.0f && onCrash) {
                    e.crashCooldown = 0.12f;
                    onCrash(trHitPos, crashDir, right, tr.halfWidth, impactSpeed * 0.8f, trHitWorld);
                }
            } else {
                // Allow escaping away from an existing contact
                tr.basePos.x = candTrX;
                tr.basePos.z = candTrZ;
                tr.yaw = candTrYaw;
            }
        } else {
            // Invisible shoreline guardrail for the trailer rear axle too!
            Vec3 trF = forwardFromYaw(candTrYaw);
            Vec3 trRearCheck(candTrX - trF.x * (tr.halfLength * 0.85f), 0.0f, candTrZ - trF.z * (tr.halfLength * 0.85f));
            if (!e.flooded && tr.basePos.y >= seaLevel_ - 0.1f && samplePointFloor(trRearCheck.x, trRearCheck.z) < seaLevel_ + 0.05f &&
                samplePointFloor(trOldX - prevTrFwd.x * (tr.halfLength * 0.85f), trOldZ - prevTrFwd.z * (tr.halfLength * 0.85f)) >= seaLevel_ + 0.05f) {
                tr.basePos.x = trOldX;
                tr.basePos.z = trOldZ;
                tr.yaw = trOldYaw;
                e.basePos.x = oldX;
                e.basePos.z = oldZ;
                e.yaw = oldYaw;
                e.vx = 0.0f; e.vz = 0.0f; e.speed = 0.0f;
                syncEntityTransform(e, oldX, oldZ, w, props, physics);
            } else {
                tr.basePos.x = candTrX;
                tr.basePos.z = candTrZ;
                tr.yaw = candTrYaw;
            }
        }

        // Trailer follows fifth-wheel height at its kingpin while pitching realistically toward ground/seabed at its rear axle
        Vec3 trFwd = forwardFromYaw(tr.yaw);
        Vec3 trRear = Vec3(tr.basePos.x - trFwd.x * (tr.halfLength * 0.7f), tr.basePos.y, tr.basePos.z - trFwd.z * (tr.halfLength * 0.7f));
        const float trTerrY = terrain.height(trRear.x, trRear.z);
        float trRearY = trTerrY;
        {
            float sy = std::max(e.basePos.y, tr.basePos.y) + 1.5f;
            Physics::RayHit rh = physics.castRayIgnore(Vec3(trRear.x, sy, trRear.z), Vec3(0, -1, 0), 26.0f, selfIgnore);
            if (rh.hit && rh.point.y <= sy) trRearY = std::max(trTerrY, rh.point.y);
        }
        const float rearTargetY = trRearY;
        const float fwY = e.basePos.y;
        tr.basePos.y = fwY * 0.5f + rearTargetY * 0.5f;
        float trPitch = std::atan2(rearTargetY - fwY, std::max(1.0f, tr.halfLength * 1.4f));
        tr.pitch += (std::clamp(trPitch, -0.65f, 0.65f) - tr.pitch) * std::min(1.0f, dt * 8.0f);
        // Phase 11: Spin trailer wheels by dsTr AND update each trailer wheel's independent raycast suspension!
        const Quat trRotForSusp = Quat::axisAngle(Vec3(0, 1, 0), tr.yaw);
        for (RigWheel& rw : tr.wheels) {
            if (rw.radius > 0.05f) rw.spin += dsTr / rw.radius;
            const float travel = std::clamp(rw.suspTravel, 0.16f, 0.36f);
            Vec3 mWorld = tr.basePos + trRotForSusp.rotate(Vec3(rw.localPos.x, rw.localPos.y + travel, rw.localPos.z));
            const float terrY = terrain.height(mWorld.x, mWorld.z);
            float gY = terrY;
            Physics::RayHit rh = physics.castRayIgnore(mWorld, Vec3(0, -1, 0), travel * 2.0f + rw.radius + 0.45f, selfIgnore);
            if (rh.hit && rh.point.y <= mWorld.y - 0.05f) gY = std::max(terrY, rh.point.y);
            const float diff = gY - (tr.basePos.y + rw.localPos.y - rw.radius);
            rw.grounded = (diff >= -travel * 1.15f);
            rw.compression = rw.grounded ? std::clamp(0.5f + diff / std::max(0.08f, travel), 0.0f, 1.0f) : 0.0f;
            const float targetOff = rw.grounded ? std::clamp((rw.compression - 0.5f) * travel, -0.07f, 0.08f) : (-travel * 0.30f);
            rw.suspOffset += (targetOff - rw.suspOffset) * std::min(1.0f, dt * 16.0f);
        }
        syncEntityTransform(tr, trOldX, trOldZ, w, props, physics);
        // Carry all containers resting on this trailer (e.g. EVER-STUCK) cleanly in lockstep!
        const Quat trRot = vehicleRotation(tr);
        for (const auto& ac : tr.cargo) {
            if (ac.propIndex < 0 || ac.propIndex >= (int)w.props.size()) continue;
            world::PropInstance& cp = w.props[ac.propIndex];
            float cox = cp.x, coz = cp.z;
            Vec3 wp = tr.basePos + trRot.rotate(ac.localOffset);
            cp.x = wp.x; cp.y = wp.y; cp.z = wp.z;
            cp.yaw = wrapAngle(tr.yaw + ac.relYaw);
            props.moveInstance((uint32_t)ac.propIndex, cox, coz, cp.x, cp.y, cp.z, cp.yaw, physics);
        }
    }

    // 8. Carried container hangs flush beneath the spreader tip, oriented perpendicular across the boom
    if (isLiftKind(e.kind) && e.attached && e.heldContainerProp >= 0 && e.heldContainerProp < (int)w.props.size()) {
        world::PropInstance& cp = w.props[e.heldContainerProp];
        float ox = cp.x, oz = cp.z;
        Vec3 carry = computeCarryPoint(e);
        float contH = 2.59f;
        if (cp.templateId < w.propTemplates.size()) {
            const auto& ct = w.propTemplates[cp.templateId];
            contH = std::max(0.5f, (float)ct.sy * ct.voxelSize);
        }
        cp.x = carry.x;
        cp.z = carry.z;
        cp.y = std::max(e.basePos.y + 0.05f, carry.y - (e.kind == PortEntityKind::ReachStacker ? contH : 0.0f));
        cp.yaw = (e.kind == PortEntityKind::ReachStacker) ? wrapAngle(e.yaw + kPi * 0.5f) : e.yaw;
        bool syncedEntity = false;
        for (PortEntity& lifted : entities_) {
            if ((int)lifted.propIndex == e.heldContainerProp) {
                lifted.basePos = Vec3(cp.x, cp.y, cp.z);
                lifted.yaw = cp.yaw;
                lifted.pitch = e.pitch;
                lifted.roll = e.roll;
                lifted.vx = 0.0f; lifted.vz = 0.0f; lifted.vy = 0.0f; lifted.speed = 0.0f;
                props.setInstanceTransform(lifted.propIndex, lifted.basePos, vehicleRotation(lifted),
                                           lifted.hasRig ? lifted.chassisYOffset : 0.0f, physics);
                props.moveInstance(lifted.propIndex, ox, oz, cp.x, cp.y, cp.z, cp.yaw, physics);
                syncedEntity = true;
                break;
            }
        }
        if (!syncedEntity) {
            props.moveInstance((uint32_t)e.heldContainerProp, ox, oz, cp.x, cp.y, cp.z, cp.yaw, physics);
        }
    }
}

void PortEntities::emitArticulatedDraws(std::vector<PropDraw>& out, const Props& props) const {
    for (const PortEntity& e : entities_) {
        if (!e.hasRig) continue;
        if (props.isRemoved(e.propIndex)) continue;
        Quat baseRot = vehicleRotation(e);
        Mat4 chassisMat = Mat4::translation(e.basePos) * Mat4::rotation(baseRot);

        // Wheels: translate to wheel center -> steer around Y -> spin around X -> offset by template voxel pivot
        for (const RigWheel& rw : e.wheels) {
            float steerYaw = rw.steerable ? (e.kind == PortEntityKind::ReachStacker || e.kind == PortEntityKind::Forklift ? -e.steerAngle : e.steerAngle) : 0.0f;
            Quat wRot = Quat::axisAngle(Vec3(0, 1, 0), steerYaw) * Quat::axisAngle(Vec3(1, 0, 0), rw.spin);
            Vec3 pvOffset(-rw.pivotVox.x * rw.voxelSize, -rw.pivotVox.y * rw.voxelSize, -rw.pivotVox.z * rw.voxelSize);
            Mat4 m = chassisMat * Mat4::translation(rw.localPos + Vec3(0.0f, rw.suspOffset, 0.0f)) * Mat4::rotation(wRot) * Mat4::translation(pvOffset) * Mat4::scale(Vec3(rw.voxelSize));
            out.push_back({rw.templateId, m});
        }

        // Articulated boom / spreader / forks
        for (const RigJoint& j : e.joints) {
            Vec3 pvOffset(-j.pivotVox.x * j.voxelSize, -j.pivotVox.y * j.voxelSize, -j.pivotVox.z * j.voxelSize);
            if (j.isPrismatic) {
                Vec3 offset = j.axis * j.value;
                Mat4 m = chassisMat * Mat4::translation(j.pivot + offset) * Mat4::translation(pvOffset) * Mat4::scale(Vec3(j.voxelSize));
                out.push_back({j.templateId, m});
            } else if (j.name == "spreader") {
                // Keep spreader horizontally level at the boom tip
                float boomAngle = 0.0f;
                Vec3 boomPivot(0.0f, 3.5f, -3.0f);
                for (const RigJoint& b : e.joints) {
                    if (b.name == "boom") { boomAngle = b.value; boomPivot = b.pivot; }
                }
                Vec3 rel = j.pivot - boomPivot;
                Vec3 tipLocal = boomPivot + Quat::axisAngle(Vec3(1, 0, 0), -boomAngle).rotate(rel);
                Mat4 m = chassisMat * Mat4::translation(tipLocal) * Mat4::translation(pvOffset) * Mat4::scale(Vec3(j.voxelSize));
                out.push_back({j.templateId, m});
            } else {
                Quat jRot = Quat::axisAngle(j.axis, -j.value);
                Mat4 m = chassisMat * Mat4::translation(j.pivot) * Mat4::rotation(jRot) * Mat4::translation(pvOffset) * Mat4::scale(Vec3(j.voxelSize));
                out.push_back({j.templateId, m});
            }
        }
    }
}

bool PortEntities::getChaseCamera(const Vec3& lookDir, Vec3& outCamPos, Vec3& outTarget) const {
    if (activeIdx_ < 0 || activeIdx_ >= (int)entities_.size()) return false;
    const PortEntity& e = entities_[activeIdx_];
    outTarget = e.basePos + Vec3(0.0f, e.chaseHeight, 0.0f);
    outCamPos = outTarget - lookDir * e.chaseDist;
    if (outCamPos.y < seaLevel_ + 0.6f) outCamPos.y = seaLevel_ + 0.6f;
    return true;
}

}  // namespace ag
