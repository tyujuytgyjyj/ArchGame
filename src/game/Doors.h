// Doors that open: every door leaf in the world - a one-voxel-thick panel of wood or sheet metal standing in an opening, with
// air on both of its faces - becomes a real door. Its voxels leave the static world (booked in the voxel ledger as fittings) and
// a kinematic body takes their place; the body turns about the hinge (or rises, for a roll-up door), so the collision opens with
// the leaf. Closed doors also block the volumetric smoke. A blast can blow a leaf off: it becomes a voxel body (debris).
//
// The decisions (open / close / locked rattle, which way to swing, what to do when blocked) come from
// scripts/door_controller.lua; everything physical stays here.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Math.h"
#include "physics/Physics.h"

namespace ag {

class VoxelWorld;
class Destruction;
class VolumeSmoke;
class ScriptHost;
struct FrameData;
struct MaterialTables;

struct DoorVoxel { int x, y, z; uint8_t pal; };

struct Door {
    enum Kind : uint8_t { Hinged = 0, RollUp = 1, Sliding = 2 };
    uint32_t id = 0;
    Kind kind = Hinged;
    bool controlled = false;      // an elevator landing door: opened and closed by the elevator, not by the player
    bool locked = false, broken = false;
    // geometry of the closed leaf (world metres)
    Vec3 hinge;                   // hinged: the bottom of the hinge axis; others: the bottom centre of the leaf
    Vec3 along;                   // horizontal unit vector across the leaf (hinged: from the hinge to the free edge)
    Vec3 normal;                  // horizontal unit normal of the leaf
    float width = 1.0f, height = 2.1f, thick = 0.125f;
    // motion
    float pos = 0.0f;             // hinged: angle (rad); roll-up: metres raised; sliding: metres slid
    float target = 0.0f;
    float maxPos = 1.6f;          // fully open
    float speed = 1.7f;           // units per second
    int swing = 1;                // hinged: +1 / -1 about +Y
    float blockedFor = 0.0f;
    bool blocked = false;
    float hp = 1.0f;
    uint32_t color = 0xFF808080;
    std::vector<DoorVoxel> voxels;
    JPH::BodyID body;
    int vx0 = 0, vy0 = 0, vz0 = 0, vx1 = 0, vy1 = 0, vz1 = 0;   // the voxel box of the closed leaf (exclusive max)
    std::string state() const;
    // pose of the leaf box: centre and rotation
    void pose(Vec3& centre, Quat& rot) const;
    void poseAt(float p, Vec3& centre, Quat& rot) const;
    bool closed() const { return pos <= 1e-3f && target <= 1e-3f; }
};

class DoorSystem {
public:
    DoorSystem(VoxelWorld& world, Physics& phys, Destruction& des, VolumeSmoke* smoke, ScriptHost* scripts);
    ~DoorSystem();

    // voxels the elevator owns: a leaf inside one of these boxes is not turned into an ordinary door
    void claim(int x0, int y0, int z0, int x1, int y1, int z1);
    // Finds the door leaves in the loaded chunks within radius of focus (each chunk once), makes bodies for the doors near the
    // player and drops those far away, moves every door towards its target, and keeps the smoke blockers up to date.
    void update(float dt, const Vec3& focus, const Vec3& playerFeet, float playerRadius, float playerHeight);

    // The door the player is facing within reach, and the prompt for it. false = none.
    struct Target { uint32_t id = 0; float dist = 0; std::string prompt; std::string what; };
    bool target(const Vec3& eye, const Vec3& fwd, Target& out) const;
    // [E] on a door: runs the script's decision. msg: what happened (for the HUD). Returns the sound name to play ("" none).
    std::string interact(uint32_t id, const Vec3& playerPos, std::string& msg);
    void onExplosion(const Vec3& centre, float radius, float power);
    void draw(FrameData& f, const Vec3& cam) const;

    // a sliding door the elevator drives (landing doors)
    uint32_t addSliding(const std::vector<DoorVoxel>& leaf, const Vec3& slideDir);
    void command(uint32_t id, bool open);
    const Door* door(uint32_t id) const;
    Door* doorMut(uint32_t id);
    const std::unordered_map<uint32_t, Door>& doors() const { return doors_; }

    struct Stats { int found = 0, bodies = 0, blownOff = 0, blockedEvents = 0, chunksScanned = 0, fellWithWall = 0; float lastScanMs = 0; };
    const Stats& stats() const { return stats_; }
    float reach = 2.2f;   // metres from the eye to the leaf for the prompt to show

private:
    float frameCheck_ = 0.0f;
    bool frameStands(const Door& d) const;   // is there still a wall to hang it in (a jamb or the lintel, and the sill)?
    VoxelWorld& world_;
    Physics& phys_;
    Destruction& des_;
    VolumeSmoke* smoke_;
    ScriptHost* scripts_;
    std::unordered_map<uint32_t, Door> doors_;
    std::unordered_map<uint64_t, uint32_t> byKey_;   // packed min voxel of a leaf -> door
    std::unordered_set<uint64_t> scanned_;           // chunk keys already scanned (cleared when a chunk is unloaded)
    std::vector<std::array<int, 6>> claims_;
    uint32_t nextId_ = 1;
    Stats stats_;
    JPH::ShapeRefC shapeFor(const Door& d) const;
    void scanChunk(int cx, int cy, int cz);
    bool tryLeaf(int x, int y, int z, std::unordered_set<uint64_t>& seen);
    void makeBody(Door& d);
    void dropBody(Door& d);
    bool obstructed(const Door& d, float p, const Vec3& feet, float radius, float height) const;
    float freeAngle(const Door& d, int swing) const;   // how far a hinged leaf can swing that way before walls or furniture
    void blowOff(Door& d, const Vec3& from, float power);
};

}  // namespace ag
