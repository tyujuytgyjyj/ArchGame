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
    if (nm.rfind("forklift", 0) == 0) {
        proto.enterRange = 6.0f; proto.maxSpeed = 9.5f; proto.accel = 8.5f; proto.turnRate = 2.0f;
        proto.chaseDist = 7.5f; proto.chaseHeight = 2.2f;
        proto.halfLength = 1.9f; proto.halfWidth = 0.85f;
        proto.exitLocalOffset = Vec3(-2.3f, 0.25f, 0.0f);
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
    pi.y = e.basePos.y + (e.hasRig ? 0.25f : 0.0f);
    pi.z = e.basePos.z;
    (void)chYOff;
    pi.yaw = e.yaw;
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
                            p.y = e.basePos.y - pv.y * vs;  // align chassis bottom cleanly above wheel arches (e.g. -8 * 0.03125 = +0.25 m)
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
        "train", "locomotive", "rail", "wagon", "truck", "semi_", "tractor", "trailer",
        "chassis_", "forklift", "reach_stacker", "reachstacker", "building", "shed",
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
        "bag", "sack", "reefer", "flat_rack", "open_top", "machinery", "generator"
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

} // namespace

void PortEntities::step(float dt, float throttle, float steer, bool spacePressed, bool lmbDown, bool rmbDown,
                        world::World& w, Props& props, Physics& physics, const TerrainSystem& terrain, ScriptHost* /*scripts*/,
                        std::string& outNotice, bool& outForceExit, Vec3& outForceExitPos, CrashFn onCrash, PropHitFn onPropHit) {
    outNotice.clear();
    outForceExit = false;
    // Always simulate gravity & water sinking for ANY airborne or flooded unoccupied vehicle (so it settles on the seabed, never freezes mid-water)
    auto stepPassivePhysics = [&](PortEntity& pe, float stepDt) {
        if (pe.kind == PortEntityKind::Trailer) return;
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
                for (size_t pi = 0; pi < w.props.size(); ++pi) {
                    if (props.isRemoved((uint32_t)pi)) continue;
                    const auto& p = w.props[pi];
                    if (p.templateId >= w.propTemplates.size()) continue;
                    if (!isLiftableCargo(w.propTemplates[p.templateId])) continue;
                    float d = std::hypot(p.x - probe.x, p.z - probe.z);
                    if (d > 9.5f) continue;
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
                    // Immediately drop anything left unsupported!
                    triggerUnsupportedFall(bestC);
                    outNotice = "Cargo locked!";
                } else if (blockedByStack) {
                    outNotice = "Remove upper cargo first!";
                } else {
                    outNotice = "Move closer to cargo to grab.";
                }
            }
        }
    }

    // 2. Real articulated boom / spreader / forks motion (LMB = raise, RMB = lower)
    if (isLiftKind(e.kind)) {
        const float liftDir = (lmbDown ? 1.0f : 0.0f) - (rmbDown ? 1.0f : 0.0f);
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

    // 3. Teardown-style momentum, tire friction/drift, braking weight transfer, and body roll
    const float oldX = e.basePos.x, oldZ = e.basePos.z;
    if (e.crashCooldown > 0.0f) e.crashCooldown = std::max(0.0f, e.crashCooldown - dt);

    // Smooth visual wheel steering angle (+-30 deg)
    float targetSteer = steer * 0.52f;
    e.steerAngle += (targetSteer - e.steerAngle) * std::min(1.0f, dt * 8.5f);

    Vec3 fwd = forwardFromYaw(e.yaw);
    Vec3 right(fwd.z, 0.0f, -fwd.x);
    float vFwd = e.vx * fwd.x + e.vz * fwd.z;
    float vLat = e.vx * right.x + e.vz * right.z;

    if (!e.flooded && !e.airborne) {
        // Steering scales smoothly with forward speed (heavy vehicles turn crisply with slight understeer at top speed)
        if (std::fabs(vFwd) > 0.12f && std::fabs(e.steerAngle) > 0.005f) {
            const float dirSign = (vFwd >= 0.0f) ? 1.0f : -1.0f;
            const float speedRamp = std::clamp(std::fabs(vFwd) / 3.8f, 0.18f, 1.0f);
            const float hiSpeedUndersteer = 1.0f / (1.0f + std::max(0.0f, std::fabs(vFwd) - 8.0f) * 0.06f);
            e.yaw = wrapAngle(e.yaw + (e.steerAngle / 0.52f) * e.turnRate * speedRamp * hiSpeedUndersteer * dirSign * dt);
            fwd = forwardFromYaw(e.yaw);
            right = Vec3(fwd.z, 0.0f, -fwd.x);
            vFwd = e.vx * fwd.x + e.vz * fwd.z;
            vLat = e.vx * right.x + e.vz * right.z;
        }

        // Progressive engine torque & stronger opposite-direction braking
        const bool braking = (throttle * vFwd < -0.1f);
        const float driveAccel = braking ? (e.accel * 1.95f) : e.accel;
        if (std::fabs(throttle) > 0.01f) {
            vFwd += throttle * driveAccel * dt;
        } else {
            const float rollDrag = 4.2f * dt;
            if (std::fabs(vFwd) <= rollDrag) vFwd = 0.0f;
            else vFwd -= (vFwd > 0.0f ? rollDrag : -rollDrag);
        }
        vFwd = std::clamp(vFwd, -e.maxSpeed * 0.45f, e.maxSpeed);

        // Tire lateral grip: kills sideways slide smoothly -> natural Teardown drift on hard high-speed turns!
        const float latGrip = (e.kind == PortEntityKind::Truck) ? 5.2f : 7.5f;
        vLat *= std::max(0.0f, 1.0f - latGrip * dt);

        e.vx = fwd.x * vFwd + right.x * vLat;
        e.vz = fwd.z * vFwd + right.z * vLat;
        e.speed = vFwd;

        // Subtle weight-transfer pitch (dive under braking, squat on launch) & outward cornering roll
        const float tgtDynamicPitch = braking ? (vFwd > 0.0f ? 0.045f : -0.045f) : (-throttle * 0.025f);
        const float tgtDynamicRoll = std::clamp(-steer * (vFwd / std::max(4.0f, e.maxSpeed)) * 0.085f, -0.10f, 0.10f);
        e.pitch += tgtDynamicPitch * std::min(1.0f, dt * 6.0f);
        e.roll += (tgtDynamicRoll - e.roll) * std::min(1.0f, dt * 5.0f);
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
    int hitPropIdx = -1;
    if (impactSpeed > 0.02f) {
        // 4b. Dual-height 3-ray Jolt bumper sweep with native BodyFilter (walls, buildings, portal crane legs)
        Vec3 moveDir = crashDir;
        float maxCheck = e.halfLength + impactSpeed * dt + 0.35f;
        const float latOffsets[3] = { -e.halfWidth * 0.72f, 0.0f, e.halfWidth * 0.72f };
        const float heights[2] = { 0.85f, 2.0f };
        for (float hy : heights) {
            for (float lat : latOffsets) {
                Vec3 origin = e.basePos + Vec3(0.0f, hy, 0.0f) + right * lat;
                Physics::RayHit rh = physics.castRayIgnore(origin, moveDir, maxCheck, selfIgnore);
                if (!rh.hit) continue;
                blocked = true;
                crashHitPos = Vec3(rh.point.x, e.basePos.y + 0.35f, rh.point.z);
                Vec3 n(rh.normal.x, 0.0f, rh.normal.z);
                float nLen = std::hypot(n.x, n.z);
                crashNormal = (nLen > 0.05f) ? Vec3(n.x / nLen, 0.0f, n.z / nLen) : Vec3(-crashDir.x, 0.0f, -crashDir.z);
                hitWorldVoxel = (tagOf(rh.userData) != BodyTag::StaticProp);
                break;
            }
            if (blocked) break;
        }

        // 4c. Bulletproof AABB overlap with minimum-translation push-out against ALL non-portal props (containers, trucks, sheds!)
        const float vc = std::fabs(std::cos(e.yaw));
        const float vsin = std::fabs(std::sin(e.yaw));
        const float vHx = (e.halfWidth * vc + e.halfLength * vsin) * 0.90f;
        const float vHz = (e.halfWidth * vsin + e.halfLength * vc) * 0.90f;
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

            const float lx = (float)t.sx * 0.5f * t.voxelSize;
            const float lz = (float)t.sz * 0.5f * t.voxelSize;
            const float pc = std::fabs(std::cos(p.yaw));
            const float ps = std::fabs(std::sin(p.yaw));
            const float pHx = lx * pc + lz * ps;
            const float pHz = lx * ps + lz * pc;

            const float dx = nextX - p.x;
            const float dz = nextZ - p.z;
            const float ox = (vHx + pHx) - std::fabs(dx);
            const float oz = (vHz + pHz) - std::fabs(dz);
            if (ox > 0.0f && oz > 0.0f) {
                blocked = true;
                hitSolidProp = true;
                hitPropIdx = (int)pi;
                crashHitPos = Vec3((nextX + p.x) * 0.5f, e.basePos.y + 0.35f, (nextZ + p.z) * 0.5f);
                // Minimum-translation push-out + normal for realistic Teardown sliding deflection!
                if (ox < oz) {
                    float sgn = (dx >= 0.0f ? 1.0f : -1.0f);
                    nextX += sgn * ox * 1.02f;
                    crashNormal = Vec3(sgn, 0.0f, 0.0f);
                } else {
                    float sgn = (dz >= 0.0f ? 1.0f : -1.0f);
                    nextZ += sgn * oz * 1.02f;
                    crashNormal = Vec3(0.0f, 0.0f, sgn);
                }
            }
        }
    }

    if (blocked) {
        // Real Teardown dynamic prop conversion on impact (containers, tanks, crates, barrels wake up & tumble!)
        if (hitSolidProp && hitPropIdx >= 0 && impactSpeed >= 2.8f && onPropHit) {
            bool isEntityProp = false;
            for (const PortEntity& other : entities_) {
                if ((int)other.propIndex == hitPropIdx) { isEntityProp = true; break; }
            }
            const auto& hp = w.props[hitPropIdx];
            if (!isEntityProp && hp.templateId < w.propTemplates.size() && isLiftableCargo(w.propTemplates[hp.templateId])) {
                for (PortEntity& other : entities_) {
                    other.cargo.erase(std::remove_if(other.cargo.begin(), other.cargo.end(),
                        [&](const PortEntity::AttachedCargo& c) { return c.propIndex == hitPropIdx; }), other.cargo.end());
                }
                float propKeep = onPropHit((uint32_t)hitPropIdx, crashHitPos, crashDir, impactSpeed);
                if (propKeep >= 0.0f) {
                    triggerUnsupportedFall(hitPropIdx);
                    e.hp = std::max(0.0f, e.hp - impactSpeed * 1.2f);
                    e.pitch += (e.speed >= 0.0f ? 0.08f : -0.08f);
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
        if (impactSpeed >= 2.5f && e.crashCooldown <= 0.0f && onCrash) {
            e.hp = std::max(0.0f, e.hp - impactSpeed * 2.0f);
            e.crashCooldown = 0.10f;
            e.pitch += (e.speed >= 0.0f ? 0.10f : -0.10f);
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
            e.basePos.x = hitSolidProp ? nextX : oldX;
            e.basePos.z = hitSolidProp ? nextZ : oldZ;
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

    bool hC = false, hF = false, hB = false, hL = false, hR = false;
    float gC = sampleGround(e.basePos, hC);
    float gF = sampleGround(e.basePos + fwd * (e.halfLength * 0.65f), hF);
    float gB = sampleGround(e.basePos - fwd * (e.halfLength * 0.65f), hB);
    float gL = sampleGround(e.basePos - right * (e.halfWidth * 0.8f), hL);
    float gR = sampleGround(e.basePos + right * (e.halfWidth * 0.8f), hR);

    // Unbreakable floor: solid on quay/road/terrain; tips and sinks cleanly to actual seabed over water
    const float targetGround = gC;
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
        float tgtPitch = (hF && hB) ? std::atan2(gB - gF, e.halfLength * 1.3f) : 0.0f;
        float tgtRoll = (hL && hR) ? std::atan2(gL - gR, e.halfWidth * 1.6f) : 0.0f;
        e.pitch += (std::clamp(tgtPitch, -0.45f, 0.45f) - e.pitch) * std::min(1.0f, dt * 8.0f);
        e.roll += (std::clamp(tgtRoll, -0.45f, 0.45f) - e.roll) * std::min(1.0f, dt * 8.0f);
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

    // 7. Articulated trailer follow using exact fifth-wheel <-> kingpin distance
    if (e.attached && e.attachedIdx >= 0 && e.attachedIdx < (int)entities_.size()) {
        PortEntity& tr = entities_[e.attachedIdx];
        float trOldX = tr.basePos.x, trOldZ = tr.basePos.z;
        Quat q = Quat::axisAngle(Vec3(0, 1, 0), e.yaw);
        Vec3 fwWorld = e.basePos + q.rotate(e.hitchPos);
        Vec3 toTr = Vec3(tr.basePos.x - fwWorld.x, 0.0f, tr.basePos.z - fwWorld.z);
        float len = std::hypot(toTr.x, toTr.z);
        if (len > 0.01f) {
            Vec3 dir = Vec3(toTr.x / len, 0.0f, toTr.z / len);
            float rawTrYaw = std::atan2(-dir.x, -dir.z);
            // Physical fifth-wheel jackknife stop (prevents trailer folding 180 deg into the cab!)
            constexpr float kMaxHitchAngle = 1.25f; // ~71.6 degrees max articulation
            float relYaw = wrapAngle(rawTrYaw - e.yaw);
            relYaw = std::clamp(relYaw, -kMaxHitchAngle, kMaxHitchAngle);
            tr.yaw = wrapAngle(e.yaw + relYaw);
            Vec3 clampedFwd = forwardFromYaw(tr.yaw);
            float kpDist = std::fabs(tr.kingpinPos.z);
            tr.basePos.x = fwWorld.x - clampedFwd.x * kpDist;
            tr.basePos.z = fwWorld.z - clampedFwd.z * kpDist;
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
            for (RigWheel& rw : tr.wheels) if (rw.radius > 0.05f) rw.spin += ds / rw.radius;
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
        props.moveInstance((uint32_t)e.heldContainerProp, ox, oz, cp.x, cp.y, cp.z, cp.yaw, physics);
    }
}

void PortEntities::emitArticulatedDraws(std::vector<PropDraw>& out) const {
    for (const PortEntity& e : entities_) {
        if (!e.hasRig) continue;
        Quat baseRot = vehicleRotation(e);
        Mat4 chassisMat = Mat4::translation(e.basePos) * Mat4::rotation(baseRot);

        // Wheels: translate to wheel center -> steer around Y -> spin around X -> offset by template voxel pivot
        for (const RigWheel& rw : e.wheels) {
            float steerYaw = rw.steerable ? (e.kind == PortEntityKind::ReachStacker || e.kind == PortEntityKind::Forklift ? -e.steerAngle : e.steerAngle) : 0.0f;
            Quat wRot = Quat::axisAngle(Vec3(0, 1, 0), steerYaw) * Quat::axisAngle(Vec3(1, 0, 0), rw.spin);
            Vec3 pvOffset(-rw.pivotVox.x * rw.voxelSize, -rw.pivotVox.y * rw.voxelSize, -rw.pivotVox.z * rw.voxelSize);
            Mat4 m = chassisMat * Mat4::translation(rw.localPos) * Mat4::rotation(wRot) * Mat4::translation(pvOffset) * Mat4::scale(Vec3(rw.voxelSize));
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
