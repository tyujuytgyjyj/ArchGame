// First-person player: Jolt CharacterVirtual for walking (stairs, slopes,
// pushing bodies), swimming, and a free-flying camera mode.
#pragma once

#include <Jolt/Jolt.h>

#include <Jolt/Physics/Character/CharacterVirtual.h>

#include <vector>

#include "core/Math.h"
#include "physics/Physics.h"

namespace ag {

struct PlayerInput {
    float forward = 0, right = 0;     // -1..1
    bool jump = false, crouch = false, sprint = false;
};

class TerrainSystem;

struct PlayerHit { float energy; Vec3 point; };

class Player : public JPH::CharacterContactListener {
public:
    void OnContactAdded(const JPH::CharacterVirtual* ch, const JPH::BodyID& body, const JPH::SubShapeID& sub, JPH::RVec3Arg pos,
                        JPH::Vec3Arg normal, JPH::CharacterContactSettings& settings) override;
    std::vector<PlayerHit>& hits() { return hits_; }
    void init(Physics& physics, const Vec3& feet, float yaw);
    void shutdown();
    void fixedUpdate(float dt, const PlayerInput& in, Physics& physics, const TerrainSystem& terrain, float seaLevel);
    void look(float dYaw, float dPitch);
    void addVelocity(const Vec3& dv) { pendingImpulse_ = pendingImpulse_ + dv; }
    void teleport(const Vec3& feet);
    void setFly(bool f);
    // Flood / tsunami water at the player this step (from the shallow-water simulation):
    // surface height and current. depth <= 0 = none.
    void setFlood(float surfaceY, float depth, Vec2 flow) { floodSurf_ = surfaceY; floodDepth_ = depth; floodFlow_ = flow; }
    bool sweptAway() const { return swept_; }

    Vec3 feet() const { return pos_; }
    Vec3 eye() const;
    Vec3 forward() const;      // view direction
    Vec3 flatForward() const;  // horizontal
    Vec3 right() const;
    float yaw() const { return yaw_; }
    float pitch() const { return pitch_; }
    Vec3 velocity() const { return vel_; }
    bool onGround() const { return onGround_; }
    bool flying() const { return fly_; }
    bool swimming() const { return swimming_; }
    float bobPhase() const { return bob_; }
    float crouchAmount() const { return crouch_; }
    // events consumed by the game (sounds)
    int takeSteps() { int s = steps_; steps_ = 0; return s; }
    float takeLanding() { float l = landing_; landing_ = 0; return l; }

private:
    JPH::Ref<JPH::CharacterVirtual> ch_;
    Physics* phys_ = nullptr;
    Vec3 pos_, vel_, pendingImpulse_;
    float yaw_ = 0, pitch_ = 0;
    bool onGround_ = false, fly_ = false, swimming_ = false, wasGround_ = false;
    float bob_ = 0, stepDist_ = 0, crouch_ = 0, airTime_ = 0, landing_ = 0, fallSpeed_ = 0;
    int steps_ = 0;
    float floodSurf_ = -1e9f, floodDepth_ = 0;
    Vec2 floodFlow_{0, 0};
    bool swept_ = false;
    std::vector<PlayerHit> hits_;
};

}  // namespace ag
