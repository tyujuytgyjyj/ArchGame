#include "game/BuildingEntities.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

#include "core/Log.h"
#include "game/FrameData.h"
#include "game/Script.h"

namespace ag {

namespace {
inline JPH::Quat toJQ(const Quat& q) { return JPH::Quat(q.x, q.y, q.z, q.w); }

BuildingEntity::Type parseType(const std::string& s) {
    if (s == "smart_door") return BuildingEntity::SmartDoor;
    if (s == "smart_keypad") return BuildingEntity::SmartKeypad;
    if (s == "hinged_door") return BuildingEntity::HingedDoor;
    if (s == "window") return BuildingEntity::Window;
    if (s == "light_switch") return BuildingEntity::LightSwitch;
    if (s == "ceiling_lamp") return BuildingEntity::CeilingLamp;
    return BuildingEntity::HingedDoor;
}

const char* typeLabel(BuildingEntity::Type t) {
    switch (t) {
        case BuildingEntity::SmartDoor: return "Smart Door";
        case BuildingEntity::SmartKeypad: return "Smart Door Lock";
        case BuildingEntity::HingedDoor: return "Door";
        case BuildingEntity::Window: return "Window";
        case BuildingEntity::LightSwitch: return "Light Switch";
        case BuildingEntity::CeilingLamp: return "Ceiling Lamp";
    }
    return "Entity";
}

float hash01(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return (float)(x & 0xFFFFu) / 65535.0f;
}
}  // namespace

BuildingEntities::~BuildingEntities() = default;

Quat BuildingEntity::baseRot() const {
    Vec3 x = normalize(Vec3(along.x, 0.0f, along.z));
    if (length(x) < 1e-4f) x = Vec3(1, 0, 0);
    float yaw = std::atan2(-x.z, x.x);
    return Quat::axisAngle(Vec3(0, 1, 0), yaw);
}

void BuildingEntities::clear(Physics* phys) {
    if (phys) {
        for (auto& e : entities_) destroyBodies(e, *phys);
    }
    entities_.clear();
    debris_.clear();
    circuitOn_.clear();
    circuitLocked_.clear();
}

void BuildingEntities::createBodies(BuildingEntity& e, Physics& phys) {
    destroyBodies(e, phys);
    if (e.broken) return;
    if (e.type == BuildingEntity::SmartDoor) {
        float leafW = std::max(0.18f, 0.5f * e.width);
        JPH::ShapeRefC sh = new JPH::BoxShape(JPH::Vec3(0.5f * leafW, 0.5f * e.height, std::max(0.05f, 0.5f * e.depth)), 0.008f);
        Vec3 c0, c1; Quat q0, q1;
        computeLeafPose(e, 0, c0, q0);
        computeLeafPose(e, 1, c1, q1);
        JPH::BodyCreationSettings s0(sh.GetPtr(), toJR(c0), toJQ(q0), JPH::EMotionType::Kinematic, Layers::MOVING);
        s0.mFriction = 0.5f;
        e.bodyA = phys.bi().CreateAndAddBody(s0, JPH::EActivation::Activate);
        JPH::BodyCreationSettings s1(sh.GetPtr(), toJR(c1), toJQ(q1), JPH::EMotionType::Kinematic, Layers::MOVING);
        s1.mFriction = 0.5f;
        e.bodyB = phys.bi().CreateAndAddBody(s1, JPH::EActivation::Activate);
    } else if (e.type == BuildingEntity::HingedDoor || e.type == BuildingEntity::Window) {
        JPH::ShapeRefC sh = new JPH::BoxShape(JPH::Vec3(std::max(0.12f, 0.5f * e.width),
                                                        std::max(0.12f, 0.5f * e.height),
                                                        std::max(0.05f, 0.5f * e.depth)), 0.008f);
        Vec3 c; Quat q;
        computeLeafPose(e, 0, c, q);
        JPH::BodyCreationSettings s(sh.GetPtr(), toJR(c), toJQ(q), JPH::EMotionType::Kinematic, Layers::MOVING);
        s.mFriction = 0.5f;
        e.bodyA = phys.bi().CreateAndAddBody(s, JPH::EActivation::Activate);
    }
}

void BuildingEntities::destroyBodies(BuildingEntity& e, Physics& phys) {
    if (!e.bodyA.IsInvalid()) {
        phys.bi().RemoveBody(e.bodyA);
        phys.bi().DestroyBody(e.bodyA);
        e.bodyA = JPH::BodyID();
    }
    if (!e.bodyB.IsInvalid()) {
        phys.bi().RemoveBody(e.bodyB);
        phys.bi().DestroyBody(e.bodyB);
        e.bodyB = JPH::BodyID();
    }
}

void BuildingEntities::computeLeafPose(const BuildingEntity& e, int leaf, Vec3& outCenter, Quat& outRot) {
    Quat bq = e.baseRot();
    if (e.type == BuildingEntity::SmartDoor) {
        // Double-leaf horizontal sliding glass door centered at e.pos
        float leafW = 0.5f * e.width;
        float slide = e.openPos * (leafW * 0.90f);
        float sign = (leaf == 0) ? -1.0f : 1.0f;
        Vec3 local(sign * (0.5f * leafW + slide), 0.0f, 0.0f);
        outCenter = e.pos + bq.rotate(local);
        outRot = bq;
    } else if (e.type == BuildingEntity::Window) {
        // Horizontal SLIDING window (smooth like the smart door — zero arc rotation!)
        float slide = e.openPos * (e.width * 0.55f);
        Vec3 local(slide, 0.0f, 0.0f);
        outCenter = e.pos + bq.rotate(local);
        outRot = bq;
    } else if (e.type == BuildingEntity::HingedDoor) {
        // True hinge pivot at the left edge (-0.5*width along local X) of closed center e.pos!
        float ang = e.openPos * 1.52f;
        Quat dq = Quat::axisAngle(Vec3(0, 1, 0), ang);
        outRot = dq * bq;
        Vec3 hingeWorld = e.pos + bq.rotate(Vec3(-0.5f * e.width, 0.0f, 0.0f));
        outCenter = hingeWorld + outRot.rotate(Vec3(0.5f * e.width, 0.0f, 0.0f));
    } else {
        outCenter = e.pos;
        outRot = bq;
    }
}

void BuildingEntities::syncBodies(BuildingEntity& e, float dt, Physics& phys) {
    const float safeDt = std::max(1e-3f, dt);
    if (e.type == BuildingEntity::SmartDoor) {
        if (!e.bodyA.IsInvalid()) {
            Vec3 c; Quat q; computeLeafPose(e, 0, c, q);
            phys.bi().MoveKinematic(e.bodyA, toJR(c), toJQ(q), safeDt);
        }
        if (!e.bodyB.IsInvalid()) {
            Vec3 c; Quat q; computeLeafPose(e, 1, c, q);
            phys.bi().MoveKinematic(e.bodyB, toJR(c), toJQ(q), safeDt);
        }
    } else if (!e.bodyA.IsInvalid()) {
        Vec3 c; Quat q; computeLeafPose(e, 0, c, q);
        phys.bi().MoveKinematic(e.bodyA, toJR(c), toJQ(q), safeDt);
    }
}

bool BuildingEntities::loadManifest(const std::string& path, Physics& phys, ScriptHost*) {
    clear(&phys);
    std::ifstream f(path);
    if (!f) return false;

    std::string line;
    BuildingEntity* cur = nullptr;
    uint32_t nextId = 1;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string kw;
        ss >> kw;
        if (kw == "entity") {
            BuildingEntity e;
            std::string typeStr;
            int idNum = 0;
            ss >> idNum >> typeStr >> e.script >> e.pos.x >> e.pos.y >> e.pos.z
               >> e.along.x >> e.along.y >> e.along.z >> e.normal.x >> e.normal.y >> e.normal.z
               >> e.width >> e.height >> e.depth >> e.circuit >> e.sensorRadius;
            e.id = (idNum > 0) ? (uint32_t)idNum : nextId++;
            e.type = parseType(typeStr);
            if (!e.circuit.empty()) {
                if (e.type == BuildingEntity::CeilingLamp || e.type == BuildingEntity::LightSwitch) {
                    if (circuitOn_.find(e.circuit) == circuitOn_.end()) circuitOn_[e.circuit] = true;
                } else if (e.type == BuildingEntity::SmartDoor || e.type == BuildingEntity::SmartKeypad) {
                    if (circuitLocked_.find(e.circuit) == circuitLocked_.end()) circuitLocked_[e.circuit] = false;
                }
            }
            entities_.push_back(std::move(e));
            cur = &entities_.back();
        } else if (kw == "box" && cur) {
            EntityVoxelBox b;
            std::string hex;
            ss >> b.offset.x >> b.offset.y >> b.offset.z >> b.half.x >> b.half.y >> b.half.z >> hex >> b.flags;
            b.color = (uint32_t)std::strtoul(hex.c_str(), nullptr, 16);
            cur->boxes.push_back(b);
        }
    }

    for (auto& e : entities_) {
        createBodies(e, phys);
    }
    logf("building_entities: loaded %zu embedded interactive entities from %s", entities_.size(), path.c_str());
    return !entities_.empty();
}

void BuildingEntities::shatterEntity(BuildingEntity& e, const Vec3& blastCenter, float radius, Physics& phys) {
    if (e.broken) return;
    e.broken = true;
    e.on = false;
    destroyBodies(e, phys);

    Vec3 c; Quat q;
    int leaves = (e.type == BuildingEntity::SmartDoor) ? 2 : 1;
    uint32_t seed = e.id * 2654435761u;
    for (int leaf = 0; leaf < leaves; ++leaf) {
        computeLeafPose(e, leaf, c, q);
        for (size_t i = 0; i < e.boxes.size(); ++i) {
            const auto& b = e.boxes[i];
            Vec3 wp = c + q.rotate(b.offset);
            // Spawn 2 physical tumbling debris shards per embedded voxel box
            for (int k = 0; k < 2; ++k) {
                if (debris_.size() > 600) break;
                uint32_t s = seed + (uint32_t)(i * 17 + k * 53 + leaf * 97);
                Vec3 dir = wp - blastCenter;
                float d = length(dir);
                dir = (d > 1e-3f) ? (dir / d) : Vec3(0, 1, 0);
                float push = std::max(3.5f, (1.0f - std::min(1.0f, d / std::max(1.0f, radius))) * 14.0f);
                EntityDebrisShard sh;
                sh.pos = wp + Vec3((hash01(s) - 0.5f) * 0.25f, (hash01(s + 1) - 0.5f) * 0.25f, (hash01(s + 2) - 0.5f) * 0.25f);
                sh.vel = dir * push + Vec3((hash01(s + 3) - 0.5f) * 5.0f, 3.0f + hash01(s + 4) * 5.0f, (hash01(s + 5) - 0.5f) * 5.0f);
                sh.rot = q;
                sh.angVel = Vec3((hash01(s + 6) - 0.5f) * 8.0f, (hash01(s + 7) - 0.5f) * 8.0f, (hash01(s + 8) - 0.5f) * 8.0f);
                sh.half = Vec3(std::clamp(b.half.x * 0.45f, 0.04f, 0.22f),
                               std::clamp(b.half.y * 0.35f, 0.04f, 0.22f),
                               std::clamp(b.half.z * 0.8f, 0.025f, 0.08f));
                sh.color = b.color;
                sh.life = 14.0f;
                debris_.push_back(sh);
            }
        }
    }
}

void BuildingEntities::onExplosion(const Vec3& center, float radius, Physics& phys) {
    float effR = std::max(2.4f, radius * 1.45f);
    for (auto& e : entities_) {
        if (e.broken) continue;
        Vec3 c = e.pos;
        if (e.type == BuildingEntity::HingedDoor || e.type == BuildingEntity::Window) {
            Quat q; computeLeafPose(e, 0, c, q);
        }
        if (length(c - center) <= effR) {
            shatterEntity(e, center, effR, phys);
        }
    }
}

void BuildingEntities::step(float dt, const Vec3& playerFeet, Physics& phys, ScriptHost* scripts) {
    const float cdt = std::clamp(dt, 0.0f, 0.1f);
    for (auto& e : entities_) {
        if (e.broken) continue;
        if (e.type == BuildingEntity::SmartDoor) {
            bool locked = (!e.circuit.empty() && circuitLocked_.count(e.circuit)) ? circuitLocked_[e.circuit] : e.locked;
            e.locked = locked;
            float dist = length(Vec3(playerFeet.x - e.pos.x, playerFeet.y - e.pos.y, playerFeet.z - e.pos.z));
            std::string decision;
            if (scripts && scripts->ok() && !e.script.empty()) {
                ScriptHost::Table arg;
                arg.push_back({"dist", ScriptHost::Val::num(dist)});
                arg.push_back({"locked", ScriptHost::Val::boolean(locked)});
                arg.push_back({"pos", ScriptHost::Val::num(e.openPos)});
                arg.push_back({"sensor_r", ScriptHost::Val::num(e.sensorRadius)});
                decision = scripts->callStr(e.script.c_str(), "update", arg);
            }
            if (decision == "open") e.openTarget = 1.0f;
            else if (decision == "close") e.openTarget = 0.0f;
            else e.openTarget = (!locked && dist <= e.sensorRadius) ? 1.0f : 0.0f;

            float speed = 2.6f;
            if (std::abs(e.openTarget - e.openPos) > 1e-4f) {
                float stepV = std::min(std::abs(e.openTarget - e.openPos), speed * cdt);
                e.openPos += (e.openTarget > e.openPos) ? stepV : -stepV;
                syncBodies(e, cdt, phys);
            }
        } else if (e.type == BuildingEntity::HingedDoor || e.type == BuildingEntity::Window) {
            float speed = (e.type == BuildingEntity::HingedDoor) ? 3.2f : 2.8f;
            if (std::abs(e.openTarget - e.openPos) > 1e-4f) {
                float stepV = std::min(std::abs(e.openTarget - e.openPos), speed * cdt);
                e.openPos += (e.openTarget > e.openPos) ? stepV : -stepV;
                syncBodies(e, cdt, phys);
            }
        } else if (e.type == BuildingEntity::CeilingLamp || e.type == BuildingEntity::LightSwitch) {
            if (!e.circuit.empty() && circuitOn_.count(e.circuit)) {
                e.on = circuitOn_[e.circuit];
            }
        } else if (e.type == BuildingEntity::SmartKeypad) {
            if (!e.circuit.empty() && circuitLocked_.count(e.circuit)) {
                e.locked = circuitLocked_[e.circuit];
            }
        }
    }

    // Simple ballistic debris update for blasted entity shards
    for (size_t i = 0; i < debris_.size();) {
        auto& sh = debris_[i];
        sh.life -= cdt;
        if (sh.life <= 0.0f) {
            debris_[i] = debris_.back();
            debris_.pop_back();
            continue;
        }
        sh.vel.y -= 18.0f * cdt;
        sh.pos += sh.vel * cdt;
        if (sh.pos.y < 0.06f) {
            sh.pos.y = 0.06f;
            sh.vel.y = -sh.vel.y * 0.25f;
            sh.vel.x *= 0.72f;
            sh.vel.z *= 0.72f;
            sh.angVel *= 0.65f;
        }
        float aw = length(sh.angVel);
        if (aw > 1e-3f) sh.rot = Quat::axisAngle(sh.angVel / aw, aw * cdt) * sh.rot;
        ++i;
    }
}

const BuildingEntity* BuildingEntities::findBestTarget(const Vec3& eye, const Vec3& fwd, float& outDist) const {
    const BuildingEntity* best = nullptr;
    float bestScore = 1e9f;
    outDist = 1e9f;
    for (const auto& e : entities_) {
        if (e.broken) continue;
        if (e.type == BuildingEntity::CeilingLamp || e.type == BuildingEntity::SmartDoor) continue;
        Vec3 tgt = e.pos;
        if (e.type == BuildingEntity::HingedDoor || e.type == BuildingEntity::Window) {
            Quat q; computeLeafPose(e, 0, tgt, q);
        }
        Vec3 to = tgt - eye;
        float d = length(to);
        if (d > 3.2f || d < 0.05f) continue;
        float align = dot(to / d, fwd);
        if (align < 0.58f) continue;
        float score = d * (1.3f - align);
        if (score < bestScore) {
            bestScore = score;
            outDist = d;
            best = &e;
        }
    }
    return best;
}

BuildingEntity* BuildingEntities::findBestTarget(const Vec3& eye, const Vec3& fwd, float& outDist) {
    return const_cast<BuildingEntity*>(static_cast<const BuildingEntities*>(this)->findBestTarget(eye, fwd, outDist));
}

bool BuildingEntities::target(const Vec3& eye, const Vec3& fwd, float& outDist, std::string& outPrompt) const {
    const BuildingEntity* e = findBestTarget(eye, fwd, outDist);
    if (!e) return false;
    switch (e->type) {
        case BuildingEntity::SmartKeypad:
            outPrompt = e->locked ? "[E] Unlock Smart Door" : "[E] Lock Smart Door";
            return true;
        case BuildingEntity::LightSwitch:
            outPrompt = e->on ? "[E] Turn Lights Off" : "[E] Turn Lights On";
            return true;
        case BuildingEntity::HingedDoor:
            outPrompt = (e->openTarget > 0.5f) ? "[E] Close Door" : "[E] Open Door";
            return true;
        case BuildingEntity::Window:
            outPrompt = (e->openTarget > 0.5f) ? "[E] Slide Window Close" : "[E] Slide Window Open";
            return true;
        default:
            return false;
    }
}

bool BuildingEntities::interact(const Vec3& eye, const Vec3& fwd, ScriptHost* scripts, std::string& outMsg) {
    float dist = 0.0f;
    BuildingEntity* best = findBestTarget(eye, fwd, dist);
    if (!best) return false;

    if (best->type == BuildingEntity::SmartKeypad) {
        std::string res;
        if (scripts && scripts->ok() && !best->script.empty()) {
            ScriptHost::Table arg;
            arg.push_back({"locked", ScriptHost::Val::boolean(best->locked)});
            res = scripts->callStr(best->script.c_str(), "interact_keypad", arg);
        }
        bool nextLocked = (res == "lock") ? true : ((res == "unlock") ? false : !best->locked);
        best->locked = nextLocked;
        if (!best->circuit.empty()) circuitLocked_[best->circuit] = nextLocked;
        outMsg = nextLocked ? "Smart Door: LOCKED" : "Smart Door: UNLOCKED (Auto Sensor Active)";
        return true;
    }

    if (best->type == BuildingEntity::LightSwitch) {
        std::string res;
        if (scripts && scripts->ok() && !best->script.empty()) {
            ScriptHost::Table arg;
            arg.push_back({"on", ScriptHost::Val::boolean(best->on)});
            arg.push_back({"circuit", ScriptHost::Val::str(best->circuit)});
            res = scripts->callStr(best->script.c_str(), "interact", arg);
        }
        bool nextOn = (res == "on") ? true : ((res == "off") ? false : !best->on);
        best->on = nextOn;
        if (!best->circuit.empty()) circuitOn_[best->circuit] = nextOn;
        outMsg = std::string("Lights [") + best->circuit + "]: " + (nextOn ? "ON" : "OFF");
        return true;
    }

    if (best->type == BuildingEntity::HingedDoor || best->type == BuildingEntity::Window) {
        std::string res;
        if (scripts && scripts->ok() && !best->script.empty()) {
            ScriptHost::Table arg;
            arg.push_back({"target", ScriptHost::Val::num(best->openTarget)});
            arg.push_back({"locked", ScriptHost::Val::boolean(best->locked)});
            res = scripts->callStr(best->script.c_str(), "interact", arg);
        }
        if (res == "open") best->openTarget = 1.0f;
        else if (res == "close") best->openTarget = 0.0f;
        else best->openTarget = (best->openTarget > 0.5f) ? 0.0f : 1.0f;
        outMsg = std::string(typeLabel(best->type)) + (best->openTarget > 0.5f ? ": Opening" : ": Closing");
        return true;
    }
    return false;
}

void BuildingEntities::draw(FrameData& f, const Vec3& cam) const {
    for (const auto& e : entities_) {
        if (e.broken) continue;
        if (length(e.pos - cam) > 120.0f) continue;

        if (e.type == BuildingEntity::SmartDoor) {
            for (int leaf = 0; leaf < 2; ++leaf) {
                Vec3 c; Quat q;
                computeLeafPose(e, leaf, c, q);
                for (const auto& b : e.boxes) {
                    f.cubes.push_back({c + q.rotate(b.offset), q, b.half, b.color, b.flags});
                }
            }
        } else if (e.type == BuildingEntity::HingedDoor || e.type == BuildingEntity::Window) {
            Vec3 c; Quat q;
            computeLeafPose(e, 0, c, q);
            for (const auto& b : e.boxes) {
                f.cubes.push_back({c + q.rotate(b.offset), q, b.half, b.color, b.flags});
            }
        } else if (e.type == BuildingEntity::CeilingLamp) {
            Quat q = e.baseRot();
            for (const auto& b : e.boxes) {
                bool isGlow = (b.flags & 1u) != 0;
                uint32_t col = (isGlow && !e.on) ? 0xFF5A5D62u : b.color;
                uint32_t flg = (isGlow && e.on) ? 1u : 0u;
                f.cubes.push_back({e.pos + q.rotate(b.offset), q, b.half, col, flg});
            }
            if (e.on) {
                LightSource ls;
                ls.p = e.pos + Vec3(0.0f, -0.35f, 0.0f);
                ls.radius = e.lightRadius;
                ls.color = e.lightColor * 2.4f;
                ls.spotCos = 2.0f;
                f.lightSources.push_back(ls);
            }
        } else if (e.type == BuildingEntity::LightSwitch || e.type == BuildingEntity::SmartKeypad) {
            Quat q = e.baseRot();
            for (const auto& b : e.boxes) {
                uint32_t col = b.color;
                uint32_t flg = b.flags;
                if ((b.flags & 1u) != 0) {
                    bool good = (e.type == BuildingEntity::SmartKeypad) ? !e.locked : e.on;
                    // ABGR: green = 0xFF55EE33, red = 0xFF3333EE
                    col = good ? 0xFF55EE33u : 0xFF3333EEu;
                    flg = 1u;
                }
                f.cubes.push_back({e.pos + q.rotate(b.offset), q, b.half, col, flg});
            }
        }
    }

    for (const auto& sh : debris_) {
        if (length(sh.pos - cam) > 100.0f) continue;
        f.cubes.push_back({sh.pos, sh.rot, sh.half, sh.color, 0u});
    }
}

}  // namespace ag
